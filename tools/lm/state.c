/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm state IMAGE: a version 3 state image's facts and a summary.
 * lm state --rewrite IN OUT: the image read and written again by the
 * codec (lm/state_image.h), which must give the same bytes.
 *
 * The image is untrusted: its prefix is read first and lm_state_facts()
 * bounds the file before the whole of it is read, and the reader checks
 * every rule before anything is printed from it.
 */

#include "state.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "file.h"
#include "lm/cadr.h"
#include "lm/state_image.h"

/* An accepted image, the machine its CPU sections make, and its physical memory. */
typedef struct state {
	lm_file_bytes_t file;
	lm_state_view_t view;
	void *fetch_storage;
	lm_cadr_t cpu;
	uint32_t *words;
	lm_cadr_physical_t memory;
	uint8_t present[LM_STATE_MAX_FRAMES / 8u];
	lm_state_identity_t identity;
} state_t;

static void
state_free(state_t *s)
{
	free(s->file.bytes);
	free(s->fetch_storage);
	free(s->words);
}

/* Reads and checks the image at path into s; prints the problem and returns false otherwise. */
static bool
state_read(const char *path, state_t *s)
{
	static uint8_t prefix[LM_STATE_PREFIX_BYTES];
	size_t align = lm_cadr_fetch_align(), storage = (lm_cadr_fetch_size() + align - 1u) / align * align;
	lm_state_facts_t facts;
	lm_state_rule_t rule;
	lm_cadr_fetch_t *fetch;
	FILE *f = fopen(path, "rb");
	size_t n;

	*s = (state_t){0};
	if (f == NULL) {
		fprintf(stderr, "lm state: cannot open %s\n", path);
		return false;
	}
	n = fread(prefix, 1, sizeof prefix, f);
	fclose(f);
	if ((rule = lm_state_facts(prefix, n, UINT64_MAX, &facts)) != LM_STATE_OK) {
		fprintf(stderr, "lm state: %s: rejected by rule %s\n", path, lm_state_rule_name(rule));
		return false;
	}
	if (!lm_read_file(path, facts.file_size, &s->file))
		return false;
	rule = lm_state_image_read(s->file.bytes, s->file.size,
	                           &(lm_state_bounds_t){.limit = facts.file_size, .frames = facts.frames,
	                                                .disk_blocks = facts.disk_blocks},
	                           &s->view);
	if (rule != LM_STATE_OK) {
		fprintf(stderr, "lm state: %s: rejected by rule %s\n", path, lm_state_rule_name(rule));
		state_free(s);
		return false;
	}
	if ((s->fetch_storage = aligned_alloc(align, storage)) == NULL ||
	    (fetch = lm_cadr_fetch_init(s->fetch_storage, storage)) == NULL ||
	    (s->words = calloc((size_t)facts.frames * LM_STATE_FRAME_WORDS, sizeof s->words[0])) == NULL) {
		fprintf(stderr, "lm state: out of memory\n");
		state_free(s);
		return false;
	}
	lm_cadr_init(&s->cpu, fetch);
	lm_state_view_cpu(&s->view, &s->cpu);
	s->memory = (lm_cadr_physical_t){.words = s->words, .frames = facts.frames};
	for (uint32_t i = 0; i < lm_state_view_frames(&s->view); i++) {
		uint32_t number;
		const uint8_t *w = lm_state_view_frame(&s->view, i, &number);

		/* Rule P5 holds number below the configured frames. */
		for (uint32_t k = 0; k < LM_STATE_FRAME_WORDS; k++)
			s->words[(size_t)number * LM_STATE_FRAME_WORDS + k] =
			    (uint32_t)w[4 * k] | (uint32_t)w[4 * k + 1] << 8 | (uint32_t)w[4 * k + 2] << 16 |
			    (uint32_t)w[4 * k + 3] << 24;
		s->present[number / 8u] |= (uint8_t)(1u << (number % 8u));
	}
	lm_state_view_identity(&s->view, &s->identity);
	return true;
}

static void
print_hex(const char *label, const uint8_t *bytes, size_t n)
{
	printf("%s ", label);
	for (size_t i = 0; i < n; i++)
		printf("%02x", bytes[i]);
	putchar('\n');
}

static void
print_partition(const char *label, const lm_state_partition_t *p)
{
	printf("%s %.4s first %" PRIu32 " length %" PRIu32 "\n", label, p->name, p->first, p->length);
	print_hex("  sha256", p->sha256, sizeof p->sha256);
}

static int
show(const char *path)
{
	state_t s;
	lm_state_disk_t disk;
	const lm_cadr_t *m = &s.cpu;

	if (!state_read(path, &s))
		return 1;
	lm_state_view_disk(&s.view, &disk);
	printf("version %u\nfile size %zu\n%s image\n", LM_STATE_IMAGE_VERSION, s.file.size,
	       lm_state_view_partial(&s.view) ? "partial" : "complete");
	printf("imem %s\ndmem %s\n", s.view.payload[LM_STATE_SECTION_IMEM] ? "present" : "omitted",
	       s.view.payload[LM_STATE_SECTION_DMEM] ? "present" : "omitted");
	printf("disk blocks %" PRIu32 "\n", s.identity.disk_blocks);
	print_hex("disk sha256", s.identity.disk_sha256, LM_SHA256_BYTES);
	print_partition("band", &s.identity.band);
	print_partition("microload", &s.identity.microload);
	print_hex("prom sha256", s.identity.prom_sha256, LM_SHA256_BYTES);
	print_hex("imem sha256", s.view.payload[LM_STATE_SECTION_IDNT] + LM_STATE_IDNT_IMEM_SHA256_AT,
	          LM_SHA256_BYTES);
	print_hex("dmem sha256", s.view.payload[LM_STATE_SECTION_IDNT] + LM_STATE_IDNT_DMEM_SHA256_AT,
	          LM_SHA256_BYTES);
	printf("frames %" PRIu32 " configured, %" PRIu32 " recorded\n", lm_state_view_configured_frames(&s.view),
	       lm_state_view_frames(&s.view));
	printf("disk write generation %" PRIu64 ", %" PRIu32 " blocks recorded\n", disk.generation,
	       lm_state_view_blocks(&s.view));
	print_hex("overlay", disk.overlay, sizeof disk.overlay);
	printf("steps %" PRIu64 "\nicount %" PRIu64 "\nvtime %" PRIu64 "\nevents %" PRIu64 "\n", m->counts.steps,
	       m->counts.icount, m->counts.vtime, m->counts.events_delivered);
	printf("upc %05" PRIo32 "\nhalted %s\nmode %03" PRIo32 "\n", m->upc, m->halted ? "yes" : "no",
	       lm_cadr_fetch_mode(m->fetch));
	state_free(&s);
	return 0;
}

static const uint8_t *
view_block(const void *context, uint32_t i, uint32_t *number)
{
	return lm_state_view_block(context, i, number);
}

static int
rewrite(const char *in, const char *out)
{
	state_t s;
	lm_state_source_t source;
	uint8_t *image = NULL;
	size_t written = 0;
	lm_state_rule_t rule;
	FILE *f;
	int status = 1;

	if (!state_read(in, &s))
		return 1;
	/* The writer hashes the machine's control store and dispatch memory: an omitted one is not there. */
	if (s.view.payload[LM_STATE_SECTION_IMEM] == NULL || s.view.payload[LM_STATE_SECTION_DMEM] == NULL) {
		fprintf(stderr, "lm state: %s omits IMEM or DMEM, which a rewrite needs\n", in);
		goto out;
	}
	source = (lm_state_source_t){
	    .identity = &s.identity,
	    .cpu = &s.cpu,
	    .memory = &s.memory,
	    .present = lm_state_view_partial(&s.view) ? s.present : NULL,
	    .blocks = {.count = lm_state_view_blocks(&s.view), .context = &s.view, .record = view_block},
	    .devs = lm_state_view_devs(&s.view),
	};
	lm_state_view_disk(&s.view, &source.disk);
	if ((image = malloc(s.file.size)) == NULL) {
		fprintf(stderr, "lm state: out of memory\n");
		goto out;
	}
	/* The rewritten image is the read one's size, or the codec changed it. */
	if ((rule = lm_state_image_write(&source, image, s.file.size, &written)) != LM_STATE_OK) {
		fprintf(stderr, "lm state: %s: the rewrite fails: %s\n", in, lm_state_rule_name(rule));
		goto out;
	}
	if ((f = lm_create_private(out)) == NULL) {
		fprintf(stderr, "lm state: cannot create %s\n", out);
		goto out;
	}
	bool ok = fwrite(image, 1, written, f) == written;

	ok = fclose(f) == 0 && ok;
	if (!ok) {
		/* Just created, never over an existing file: a partial image is not left behind. */
		unlink(out);
		fprintf(stderr, "lm state: write error on %s\n", out);
		goto out;
	}
	status = 0;
out:
	free(image);
	state_free(&s);
	return status;
}

int
lm_state_main(int argc, char **argv)
{
	if (argc == 1 && strncmp(argv[0], "--", 2) != 0)
		return show(argv[0]);
	if (argc == 3 && strcmp(argv[0], "--rewrite") == 0)
		return rewrite(argv[1], argv[2]);
	fputs("usage: lm state IMAGE\n       lm state --rewrite IN OUT\n", stderr);
	return 2;
}
