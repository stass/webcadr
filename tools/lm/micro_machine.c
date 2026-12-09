/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The machine of lm micro-record; micro_machine.h describes it. */

#include "micro_machine.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "file.h"
#include "image.h"
#include "peer_host.h"
#include "lm/cadr_chaos.h"
#include "lm/cadr_disk.h"
#include "lm/cadr_iob.h"
#include "lm/cadr_memory.h"
#include "lm/cadr_tv.h"
#include "lm/disk_overlay.h"
#include "lm/disk.h"
#include "lm/events.h"
#include "lm/pack.h"
#include "lm/peer.h"
#include "lm/site.h"
#include "lm/state_core.h"
#include "lm/store.h"
#include "lm/upload.h"

/* The reference's memory, 2048K words ([memory] size in reference/run-usim.sh). */
#define MEMORY_FRAMES 8192u
#define FRAME_WORDS 256u

/* Every packet the peer delivers can be recorded as a chaos line the log reads back. */
_Static_assert(LM_PEER_PACKET_WORDS <= LM_EVENT_CHAOS_MAX_WORDS, "a peer packet fits a chaos line");

_Static_assert(LM_DISK_BLOCK_BYTES == LM_CADR_DISK_BLOCK_BYTES, "one block size");

struct lm_micro_machine {
	lm_cadr_t m;
	lm_cadr_measure_t measure;
	lm_cadr_memory_t memory;
	lm_cadr_bus_t bus;
	lm_cadr_disk_t disk;
	lm_cadr_iob_t iob;
	lm_cadr_tv_t tv;
	lm_cadr_chaos_t chaos;
	void *fetch_storage;
	uint32_t *words;
	/* The disk: the image read through fd, the label, the disk layer's overlay. */
	int fd;
	lm_disk_t image;
	lm_disk_label_t label;
	uint32_t *slots;
	uint8_t (*overlay)[LM_DISK_BLOCK_BYTES];
	/* The replayed log's events and the words of its packets (lm_micro_machine_replay). */
	lm_cadr_event_t *log;
	size_t log_count;
	uint32_t *log_words;
	/* The PROM image, which a load installs again. */
	uint8_t prom[LM_CADR_PROM_IMAGE_BYTES];
	/* The machine as a state image sees it; its identity once computed (identify). */
	lm_state_core_t core;
	bool identified;
	/*
	 * The step count where lm_micro_machine_measure() started the measurement,
	 * and the H18 and step counts by address and the H14 counts it attached to
	 * measure (owned here).
	 */
	uint64_t measured_from;
	lm_cadr_address_counts_t *h18_by_address;
	lm_cadr_address_counts_t *steps_by_address;
	lm_cadr_h14_t *h14;
	/* The Chaosnet peer, the pack bytes its root store reads (NULL for no pack), and the store. */
	lm_peer_t *peer;
	uint8_t *pack;
	lm_pack_t pack_store;
	/* The upload store and the bytes it serves, and the download sink, when attached. */
	lm_upload_t *uploads;
	uint8_t **upload_bytes;
	bool downloading;
	lm_download_dir_t downloads;
	/* Where delivered inputs are recorded, the bytes written there, and where packets are traced, or NULL. */
	FILE *record;
	uint64_t recorded_bytes;
	FILE *trace;
};

/* The disk controller's block store over the disk layer (lm/disk_overlay.h). */
static bool
store_read(void *context, uint32_t block, uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES])
{
	(void)context;
	return lm_disk_read_block(block, bytes);
}

static bool
store_write(void *context, uint32_t block, const uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES])
{
	(void)context;
	return lm_disk_write_block(block, bytes);
}

/*
 * Opens the disk image read-only, reads its label and attaches it to the
 * disk layer with an in-memory write overlay, so the guest's writes
 * never reach the file. The overlay holds one block per block of the
 * disk, so it never fills (design 10.2): the boot writes thousands of
 * paging-partition blocks. The layer fills overlay slots in first-write
 * order, so resident memory grows with the distinct blocks written. The
 * image holds exactly the label's blocks; the controller's geometry is
 * the label's.
 */
static bool
attach_disk(lm_micro_machine_t *vm, const char *path, char *error, size_t size)
{
	lm_cadr_disk_store_t store;

	if (lm_image_open_quiet("lm", path, &vm->image, &vm->fd) != 0) {
		snprintf(error, size, "%s: cannot open the disk image", path);
		return false;
	}
	if (lm_image_read_label("lm", path, &vm->image, &vm->label) != 0) {
		snprintf(error, size, "%s: the disk image's label is refused", path);
		return false;
	}
	/* Checked before the overlay is allocated, so a label alone sizes nothing. */
	if (vm->image.blocks != vm->label.blocks) {
		snprintf(error, size, "%s: the image does not hold its geometry's blocks", path);
		return false;
	}
	vm->slots = calloc(vm->label.blocks, sizeof vm->slots[0]);
	vm->overlay = calloc(vm->label.blocks, sizeof vm->overlay[0]);
	if (vm->slots == NULL || vm->overlay == NULL) {
		snprintf(error, size, "out of memory");
		return false;
	}
	if (!lm_disk_attach(&(lm_disk_config_t){.label = &vm->label,
	                                        .base = &vm->image,
	                                        .slots = vm->slots,
	                                        .overlay = vm->overlay,
	                                        .capacity = vm->label.blocks})) {
		snprintf(error, size, "%s: the disk layer refuses the image", path);
		return false;
	}
	store = (lm_cadr_disk_store_t){.read = store_read,
	                               .write = store_write,
	                               .cylinders = vm->label.cylinders,
	                               .heads = vm->label.heads,
	                               .blocks_per_track = vm->label.blocks_per_track,
	                               .blocks = vm->image.blocks};
	if (!lm_cadr_disk_init(&vm->disk, &vm->memory, &store)) {
		snprintf(error, size, "%s: the disk controller refuses the image's geometry", path);
		return false;
	}
	return true;
}

/*
 * Reads the PROM image into image, which holds one byte more than the
 * profile's image to show a file that is too long, and its words into prom.
 */
static bool
read_prom(const char *path, uint8_t image[LM_CADR_PROM_IMAGE_BYTES + 1u],
          uint64_t prom[LM_CADR_PROM_WORDS], size_t *count, char *error, size_t size)
{
	size_t n;

	/* One byte more than the image shows a file that is too long. */
	if (!lm_read_prefix(path, image, LM_CADR_PROM_IMAGE_BYTES + 1u, &n)) {
		snprintf(error, size, "%s: cannot read the PROM image", path);
		return false;
	}
	if (n > LM_CADR_PROM_IMAGE_BYTES) {
		snprintf(error, size,
		         "%s: not the profile's PROM image: it is larger than a PROM; is it the disk? The PROM comes first, then the disk",
		         path);
		return false;
	}
	if (!lm_cadr_prom_read(image, n, prom, count)) {
		snprintf(error, size, "%s: not the profile's PROM image (size or SHA-256)", path);
		return false;
	}
	return true;
}

lm_micro_machine_t *
lm_micro_machine_power_on(const char *prom_path, const char *disk_path, const lm_site_t *site, char *error,
                          size_t size)
{
	static uint8_t image[LM_CADR_PROM_IMAGE_BYTES + 1u];
	uint64_t prom[LM_CADR_PROM_WORDS];
	size_t count, align = lm_cadr_fetch_align();
	/* aligned_alloc takes a whole number of alignments. */
	size_t storage = (lm_cadr_fetch_size() + align - 1u) / align * align;
	size_t words = (size_t)MEMORY_FRAMES * FRAME_WORDS;
	lm_cadr_fetch_t *fetch;
	lm_micro_machine_t *vm;

	if (!read_prom(prom_path, image, prom, &count, error, size))
		return NULL;

	vm = calloc(1, sizeof *vm);
	if (vm == NULL)
		goto out_of_memory;
	vm->fd = -1;
	if ((vm->fetch_storage = aligned_alloc(align, storage)) == NULL ||
	    (vm->words = calloc(words, sizeof vm->words[0])) == NULL)
		goto out_of_memory;
	fetch = lm_cadr_fetch_init(vm->fetch_storage, storage);
	if (fetch == NULL || !lm_cadr_memory_init(&vm->memory, vm->words, words, MEMORY_FRAMES) ||
	    !lm_cadr_power_on(&vm->m, fetch, &vm->measure, prom, count)) {
		lm_micro_machine_free(vm);
		snprintf(error, size, "power-on failed");
		return NULL;
	}
	if (!attach_disk(vm, disk_path, error, size)) {
		lm_micro_machine_free(vm);
		return NULL;
	}
	/* The reference runs deterministic time and no audio (engine 9.1). */
	vm->m.deterministic = true;
	if (!lm_cadr_iob_init(&vm->iob, &vm->m, &vm->memory, &(lm_cadr_iob_host_t){.click = NULL}) ||
	    !lm_cadr_tv_init(&vm->tv, &vm->memory) ||
	    !lm_cadr_chaos_init(&vm->chaos, &vm->memory, &vm->label, site,
	                        &(lm_cadr_chaos_host_t){.transmit = NULL})) {
		lm_micro_machine_free(vm);
		snprintf(error, size, "the device models refuse to attach");
		return NULL;
	}
	vm->bus = lm_cadr_memory_bus(&vm->memory);
	/* lm_cadr_prom_read accepted it: the profile's image, LM_CADR_PROM_IMAGE_BYTES long. */
	memcpy(vm->prom, image, LM_CADR_PROM_IMAGE_BYTES);
	vm->core = (lm_state_core_t){.cpu = &vm->m, .measure = &vm->measure, .memory = &vm->memory,
	                             .disk = &vm->disk, .iob = &vm->iob, .tv = &vm->tv, .chaos = &vm->chaos};
	return vm;

out_of_memory:
	lm_micro_machine_free(vm);
	snprintf(error, size, "out of memory");
	return NULL;
}

/* Frees the peer and everything it serves or writes to. */
static void
detach_peer(lm_micro_machine_t *vm)
{
	free(vm->peer);
	vm->peer = NULL;
	free(vm->pack);
	vm->pack = NULL;
	for (uint32_t i = 0; vm->uploads != NULL && vm->upload_bytes != NULL && i < vm->uploads->store.count; i++)
		free(vm->upload_bytes[i]);
	free(vm->upload_bytes);
	vm->upload_bytes = NULL;
	free(vm->uploads);
	vm->uploads = NULL;
	if (vm->downloading)
		lm_download_dir_close(&vm->downloads);
	vm->downloading = false;
}

void
lm_micro_machine_free(lm_micro_machine_t *vm)
{
	if (vm != NULL) {
		lm_disk_detach();
		if (vm->fd >= 0)
			close(vm->fd);
		free(vm->fetch_storage);
		free(vm->words);
		free(vm->slots);
		free(vm->overlay);
		free(vm->log);
		free(vm->log_words);
		free(vm->memory.histogram);
		free(vm->h18_by_address);
		free(vm->steps_by_address);
		free(vm->h14);
		detach_peer(vm);
	}
	free(vm);
}

/*
 * Reads the event log at path into the machine's log. An empty log still
 * holds one zeroed slot, so vm->log marks a log read.
 */
static bool
read_log(lm_micro_machine_t *vm, const char *path, char *error, size_t size)
{
	lm_file_bytes_t file;
	lm_event_log_t log;
	lm_cadr_event_t *events = NULL;
	uint32_t *words = NULL;
	uint64_t at;
	const char *rule;

	if (!lm_read_file(path, LM_EVENTS_MAX_BYTES, &file)) {
		snprintf(error, size, "cannot read the event log %s", path);
		return false;
	}
	if ((rule = lm_event_log_parse(file.bytes, file.size, &log, &at)) != NULL)
		snprintf(error, size, "%s line %" PRIu64 ": %s", path, at, rule);
	else if ((events = calloc(log.events > 0 ? (size_t)log.events : 1u, sizeof events[0])) == NULL ||
	         (log.chaos_words > 0 && (words = calloc((size_t)log.chaos_words, sizeof words[0])) == NULL)) {
		rule = "out of memory";
		snprintf(error, size, "%s", rule);
	} else if ((rule = lm_event_log_run_events(&log, events, words, &at)) != NULL)
		snprintf(error, size, "%s event %" PRIu64 " (from 0): %s", path, at, rule);
	free(file.bytes);
	if (rule != NULL) {
		free(events);
		free(words);
		return false;
	}
	vm->log = events;
	vm->log_words = words;
	vm->log_count = (size_t)log.events;
	return true;
}

/* Undoes read_log, for a log refused after it was read. */
static void
drop_log(lm_micro_machine_t *vm)
{
	free(vm->log);
	free(vm->log_words);
	vm->log = NULL;
	vm->log_words = NULL;
	vm->log_count = 0;
}

/* True when the log holds a packet. */
static bool
log_holds_packets(const lm_micro_machine_t *vm)
{
	for (size_t i = 0; i < vm->log_count; i++)
		if (vm->log[i].kind == LM_CADR_EVENT_CHAOS)
			return true;
	return false;
}

/*
 * Whether the replayed log fits the machine's log position
 * (lm_cadr_log_fits), with the reason in error when it does not.
 */
static bool
log_fits(const lm_micro_machine_t *vm, char *error, size_t size)
{
	const lm_cadr_t *m = &vm->m;

	if (lm_cadr_log_fits(m, vm->log, vm->log_count))
		return true;
	if (m->log_position > vm->log_count)
		snprintf(error, size,
		         "the event log does not fit the state image: it holds %zu events, the image delivered %" PRIu64,
		         vm->log_count, m->log_position);
	else
		snprintf(error, size,
		         "the event log does not fit the state image: its event %" PRIu64 " (from 0) is due at %" PRIu64
		         ", after the image's icount %" PRIu64,
		         m->log_position - 1u, vm->log[m->log_position - 1u].count, m->counts.icount);
	return false;
}

bool
lm_micro_machine_replay(lm_micro_machine_t *vm, const char *path, char *error, size_t size)
{
	if (vm->log != NULL || vm->m.counts.steps != 0 || !vm->m.deterministic) {
		snprintf(error, size, "an event log is replayed once, from power-on, in deterministic time");
		return false;
	}
	if (vm->peer != NULL) {
		snprintf(error, size, "with the peer attached the log is a continuation script, not a replay");
		return false;
	}
	if (!read_log(vm, path, error, size))
		return false;
	if (!log_fits(vm, error, size)) {
		drop_log(vm);
		return false;
	}
	return true;
}

bool
lm_micro_machine_continue(lm_micro_machine_t *vm, const char *path, char *error, size_t size)
{
	size_t late;

	if (vm->log != NULL || vm->peer == NULL || !vm->m.deterministic) {
		snprintf(error, size, "a continuation script is read once, after the peer is attached, in deterministic time");
		return false;
	}
	if (!read_log(vm, path, error, size))
		return false;
	if (log_holds_packets(vm)) {
		snprintf(error, size, "the event log holds packets: with the peer attached it is the only packet source");
		drop_log(vm);
		return false;
	}
	if ((late = lm_cadr_log_continue(&vm->m, vm->log, vm->log_count)) < vm->log_count) {
		snprintf(error, size,
		         "the continuation script's event %zu (from 0) is due at %" PRIu64
		         ", before the state image's icount %" PRIu64,
		         late, vm->log[late].count, vm->m.counts.icount);
		drop_log(vm);
		return false;
	}
	return true;
}

/* --- The Chaosnet peer ------------------------------------------------------ */

/* The interface's transmit service: each packet the guest sends goes to the peer, stamped with vtime. */
static void
transmit_to_peer(void *context, const uint32_t *words, uint32_t count)
{
	lm_micro_machine_t *vm = context;
	lm_peer_receive_t result = lm_peer_receive(vm->peer, words, count, vm->m.counts.vtime);

	if (vm->trace != NULL) {
		lm_peer_trace_packet(vm->trace, "<-", words, count);
		if (result != LM_PEER_QUEUED)
			fputs(result == LM_PEER_FULL ? "peer dropped: queue full\n" : "peer dropped: not for the peer\n",
			      vm->trace);
	}
}

/*
 * Reads each upload into a new upload store (docs/chaosnet-peer.md 6.3),
 * dated mtime (seconds since 1970), printing its name and digest under
 * deterministic time. False with error set on the first refusal.
 */
static bool
load_uploads(lm_micro_machine_t *vm, const lm_micro_peer_options_t *o, uint64_t mtime, char *error, size_t size)
{
	vm->uploads = calloc(1, sizeof *vm->uploads);
	vm->upload_bytes = calloc(o->nuploads, sizeof *vm->upload_bytes);
	if (vm->uploads == NULL || vm->upload_bytes == NULL) {
		snprintf(error, size, "out of memory");
		return false;
	}
	lm_upload_open(vm->uploads);
	for (uint32_t i = 0; i < o->nuploads; i++) {
		const char *path = o->uploads[i], *slash = strrchr(path, '/');
		const char *name = slash != NULL ? slash + 1 : path;
		size_t length;
		uint8_t *bytes = lm_peer_read_upload(path, LM_UPLOAD_TOTAL_MAX - vm->uploads->total, &length, error, size);
		lm_upload_error_t refused;

		if (bytes == NULL)
			return false;
		refused = lm_upload_add(vm->uploads, name, strlen(name), bytes, length, mtime);
		if (refused != LM_UPLOAD_OK) {
			snprintf(error, size, "%s: refused: %s", path, lm_upload_strerror(refused));
			free(bytes);
			return false;
		}
		vm->upload_bytes[vm->uploads->store.count - 1u] = bytes;
		if (vm->m.deterministic)
			lm_peer_print_digest(stderr, "upload", name, bytes, length);
	}
	return true;
}

/* Writes "site NAME HOST SERVER", the addresses in octal: the run's site, an input of the run. */
static void
print_site(FILE *out, const lm_site_t *site)
{
	fprintf(out, "site %s %" PRIo32 " %" PRIo32 "\n", lm_site_name(site), lm_site_host_address(site),
	        lm_site_server_address(site));
}

lm_micro_peer_attach_t
lm_micro_machine_attach_peer(lm_micro_machine_t *vm, const lm_micro_peer_options_t *o, char *error, size_t size)
{
	lm_peer_config_t config = {0};
	const lm_site_t *site;
	bool files = o->nuploads > 0 || o->download_dir != NULL;
	uint64_t mtime;

	if (vm->peer != NULL) {
		snprintf(error, size, "the machine has a peer already");
		return LM_MICRO_PEER_REFUSED;
	}
	/* The interface's address, which a loaded image may have restored, selects the site. */
	if ((site = lm_peer_site_config(&config, vm->chaos.state.host_address)) == NULL) {
		snprintf(error, size, "no site has the interface's address %" PRIo32 ": the peer is refused",
		         vm->chaos.state.host_address);
		return LM_MICRO_PEER_ISOLATED;
	}
	if (o->has_start_time && !vm->m.deterministic) {
		snprintf(error, size, "a start time needs deterministic time");
		return LM_MICRO_PEER_REFUSED;
	}
	if (files && vm->m.deterministic && !o->has_start_time) {
		snprintf(error, size, "uploads and downloads need a start time under deterministic time");
		return LM_MICRO_PEER_REFUSED;
	}
	if (o->nuploads > 0 && vm->m.deterministic && o->start_time < LM_PEER_SECONDS_1900_TO_1970) {
		snprintf(error, size, "uploads need a start time from 1970 on");
		return LM_MICRO_PEER_REFUSED;
	}
	if (vm->log != NULL) {
		snprintf(error, size, "the peer is attached before a log is read: with it the log is a continuation script");
		return LM_MICRO_PEER_REFUSED;
	}
	if (vm->m.deterministic) {
		config.time_mode = LM_PEER_TIME_DETERMINISTIC;
		config.has_start_time = o->has_start_time;
		config.start_time = o->start_time;
		mtime = o->start_time - LM_PEER_SECONDS_1900_TO_1970;
	} else {
		config.time_mode = LM_PEER_TIME_INTERACTIVE;
		config.time_of_day = lm_peer_host_time_of_day;
		mtime = (uint64_t)time(NULL);
	}
	if (o->pack != NULL && (vm->pack = lm_peer_load_pack(o->pack, &vm->pack_store, error, size)) == NULL)
		return LM_MICRO_PEER_REFUSED;
	if (vm->m.deterministic) {
		print_site(stderr, site);
		if (vm->pack != NULL)
			lm_peer_print_digest(stderr, "pack", "index", vm->pack_store.index, vm->pack_store.index_size);
	}
	if (o->nuploads > 0 && !load_uploads(vm, o, mtime, error, size)) {
		detach_peer(vm);
		return LM_MICRO_PEER_REFUSED;
	}
	if (o->download_dir != NULL) {
		if (!lm_download_dir_open(&vm->downloads, o->download_dir, stderr, error, size)) {
			detach_peer(vm);
			return LM_MICRO_PEER_REFUSED;
		}
		vm->downloading = true;
		config.sink = &vm->downloads.sink;
		config.limits = LM_PEER_DOWNLOAD_LIMITS;
		if (o->download_limit != 0)
			config.limits.file_bytes = o->download_limit;
		/* The limit decides what the guest sees: an input of the run, like the uploads. */
		if (vm->m.deterministic)
			fprintf(stderr, "download limit %" PRIu32 "\n", config.limits.file_bytes);
	}
	vm->peer = calloc(1, sizeof *vm->peer);
	if (vm->peer == NULL || !lm_peer_init(vm->peer, &config) ||
	    (vm->pack != NULL && !lm_peer_mount(vm->peer, LM_PEER_MOUNT_ROOT, &vm->pack_store.store)) ||
	    (vm->uploads != NULL && !lm_peer_mount(vm->peer, LM_PEER_MOUNT_UPLOAD, &vm->uploads->store))) {
		snprintf(error, size, "%s", vm->peer == NULL ? "out of memory" : "the peer refuses its configuration");
		detach_peer(vm);
		return LM_MICRO_PEER_REFUSED;
	}
	vm->chaos.host = (lm_cadr_chaos_host_t){.transmit = transmit_to_peer, .context = vm};
	return LM_MICRO_PEER_ATTACHED;
}

bool
lm_micro_machine_save_disk(lm_micro_machine_t *vm, const char *path, char *error, size_t size)
{
	uint8_t block[LM_DISK_BLOCK_BYTES];
	FILE *out = lm_create_private(path);
	bool written = out != NULL;

	(void)vm; /* the disk layer is the process's (micro_machine.h) */
	for (uint32_t b = 0; written && b < lm_disk_blocks(); b++)
		written = lm_disk_read_block(b, block) && fwrite(block, sizeof block, 1, out) == 1;
	if (out != NULL && fclose(out) != 0)
		written = false;
	if (!written)
		snprintf(error, size, "%s: cannot write the disk", path);
	return written;
}

void
lm_micro_machine_trace_peer(lm_micro_machine_t *vm, FILE *trace)
{
	vm->trace = trace;
}

bool
lm_micro_machine_record(lm_micro_machine_t *vm, FILE *out)
{
	if (vm->m.counts.steps != 0 || !vm->m.deterministic)
		return false;
	vm->record = out;
	vm->recorded_bytes = (uint64_t)fprintf(out, "%s\n", LM_EVENTS_HEADER);
	return true;
}

bool
lm_micro_machine_record_fits(const lm_micro_machine_t *vm)
{
	return vm->recorded_bytes <= LM_EVENTS_MAX_BYTES;
}

/*
 * The run loop's report of a delivered input (lm_cadr_run_t.delivered):
 * one event log line at its delivery count, and a packet traced. With
 * the peer attached the log holds no packets, so every packet is the
 * peer's.
 */
static void
delivered(void *context, const lm_cadr_event_t *e)
{
	lm_micro_machine_t *vm = context;
	FILE *out = vm->record;

	/* Past the log's limit the record is refused at the end (lm_micro_machine_record_fits); writing stops. */
	if (out != NULL && vm->recorded_bytes <= LM_EVENTS_MAX_BYTES) {
		int n = 0;

		switch (e->kind) {
		case LM_CADR_EVENT_KEY:
			/* A leading 0: a one-digit code would read back as a key name. */
			n = fprintf(out, "%" PRIu64 " key 0%" PRIo32 "\n", e->count, e->word);
			break;
		case LM_CADR_EVENT_MOUSE:
			n = fprintf(out, "%" PRIu64 " mouse %d %d %u\n", e->count, e->dx, e->dy, (unsigned)e->switches);
			break;
		case LM_CADR_EVENT_CHAOS:
			n = fprintf(out, "%" PRIu64 " chaos", e->count);
			for (uint32_t i = 0; i < e->nwords; i++)
				n += fprintf(out, " %" PRIo32, e->words[i]);
			n += fputc('\n', out) == EOF ? 0 : 1;
			break;
		}
		vm->recorded_bytes += n > 0 ? (uint64_t)n : 0;
	}
	if (vm->trace != NULL && e->kind == LM_CADR_EVENT_CHAOS)
		lm_peer_trace_packet(vm->trace, "->", e->words, e->nwords);
}

/* The run loop's view of the machine: its devices, its log, the peer and the report of deliveries. */
static lm_cadr_run_t
run_of(lm_micro_machine_t *vm, bool stop_at_boundary)
{
	bool observed = vm->record != NULL || vm->trace != NULL;

	return (lm_cadr_run_t){.iob = &vm->iob,
	                       .tv = &vm->tv,
	                       .chaos = &vm->chaos,
	                       .log = vm->log,
	                       .log_count = vm->log_count,
	                       .stop_at_boundary = stop_at_boundary,
	                       .peer = vm->peer,
	                       .delivered = observed ? delivered : NULL,
	                       .delivered_context = vm};
}

lm_cadr_status_t
lm_micro_machine_run(lm_micro_machine_t *vm, uint64_t budget, bool stop_at_boundary,
                     lm_cadr_stop_t *stop)
{
	lm_cadr_run_t run = run_of(vm, stop_at_boundary);

	return lm_cadr_run(&vm->m, &vm->measure, &vm->bus, &run, budget, stop);
}

lm_cadr_status_t
lm_micro_machine_run_to(lm_micro_machine_t *vm, uint64_t boundary, uint64_t *left,
                        lm_cadr_record_digest_t *digest, lm_cadr_stop_t *stop)
{
	lm_cadr_run_t run = run_of(vm, false);

	return lm_cadr_run_to(&vm->m, &vm->measure, &vm->bus, &run, boundary, left, digest, stop);
}

lm_cadr_status_t
lm_micro_machine_step(lm_micro_machine_t *vm, lm_cadr_stop_t *stop)
{
	return lm_micro_machine_run(vm, 1, false, stop);
}

bool
lm_micro_machine_set_interactive(lm_micro_machine_t *vm)
{
	if (vm->log != NULL || vm->peer != NULL || vm->record != NULL)
		return false;
	vm->m.deterministic = false;
	return true;
}

bool
lm_micro_machine_advance_time(lm_micro_machine_t *vm, uint64_t vtime)
{
	lm_cadr_run_t run = {.iob = &vm->iob, .tv = &vm->tv};

	return lm_cadr_advance_time(&vm->m, &run, vtime);
}

const lm_cadr_tvds_t *
lm_micro_machine_tv(const lm_micro_machine_t *vm)
{
	return &vm->tv.state;
}

lm_cadr_take_t
lm_micro_machine_take_record(lm_micro_machine_t *vm, lm_cadr_record_t *r)
{
	return lm_cadr_take_record(&vm->m, r);
}

const lm_cadr_t *
lm_micro_machine_cadr(const lm_micro_machine_t *vm)
{
	return &vm->m;
}

bool
lm_micro_machine_measure(lm_micro_machine_t *vm)
{
	if (vm->memory.histogram == NULL &&
	    (vm->memory.histogram = calloc(1, sizeof *vm->memory.histogram)) == NULL)
		return false;
	if (vm->h18_by_address == NULL && (vm->h18_by_address = calloc(1, sizeof *vm->h18_by_address)) == NULL)
		return false;
	if (vm->steps_by_address == NULL && (vm->steps_by_address = calloc(1, sizeof *vm->steps_by_address)) == NULL)
		return false;
	if (vm->h14 == NULL && (vm->h14 = calloc(1, sizeof *vm->h14)) == NULL)
		return false;
	memset(vm->memory.histogram, 0, sizeof *vm->memory.histogram);
	memset(vm->h18_by_address, 0, sizeof *vm->h18_by_address);
	memset(vm->steps_by_address, 0, sizeof *vm->steps_by_address);
	memset(vm->h14, 0, sizeof *vm->h14);
	vm->measure.h18 = 0;
	vm->measure.h18_by_address = vm->h18_by_address;
	vm->measure.steps_by_address = vm->steps_by_address;
	vm->measure.h14 = vm->h14;
	vm->measured_from = vm->m.counts.steps;
	return true;
}

lm_measure_t
lm_micro_machine_measured(const lm_micro_machine_t *vm)
{
	return (lm_measure_t){.from = vm->measured_from, .to = vm->m.counts.steps, .h18 = vm->measure.h18,
	                      .h18_by_address = vm->measure.h18_by_address,
	                      .steps_by_address = vm->measure.steps_by_address, .h14 = vm->measure.h14,
	                      .histogram = vm->memory.histogram};
}

const lm_cadr_executed_t *
lm_micro_machine_executed(const lm_micro_machine_t *vm)
{
	return &vm->measure.executed;
}

bool
lm_micro_machine_interrupt(lm_micro_machine_t *vm)
{
	uint32_t value = 0;
	lm_cadr_access_t access = {0};

	return vm->bus.call(vm->bus.context, &vm->m, LM_CADR_REQUEST_INTERRUPT, &value, &access) ==
	           LM_CADR_BUS_OK &&
	       value != 0;
}

/*
 * What the host declares about what it attached (lm_state_identify),
 * computed once, at the first save or load, since it reads the whole disk
 * image.
 */
lm_state_core_t *
lm_micro_machine_core(lm_micro_machine_t *vm, char *error, size_t size)
{
	if (vm->identified)
		return &vm->core;
	if (!lm_state_identify(&vm->image, &vm->label, &vm->core.identity)) {
		snprintf(error, size, "cannot hash the disk image, or its label's current band or "
		                      "microload names no partition");
		return NULL;
	}
	vm->identified = true;
	return &vm->core;
}

const uint8_t *
lm_micro_machine_prom(const lm_micro_machine_t *vm)
{
	return vm->prom;
}

uint64_t
lm_micro_machine_state_limit(const lm_micro_machine_t *vm)
{
	return lm_state_image_max(MEMORY_FRAMES, vm->label.blocks);
}

bool
lm_micro_machine_save_state(lm_micro_machine_t *vm, const char *path, char *error, size_t size)
{
	lm_state_core_t *core = lm_micro_machine_core(vm, error, size);
	uint64_t total;
	uint8_t *image;
	size_t written = 0;
	lm_state_rule_t rule;
	bool ok;

	if (core == NULL)
		return false;
	total = lm_save_state_size(core);
	if (total > SIZE_MAX || (image = malloc((size_t)total)) == NULL) {
		snprintf(error, size, "out of memory");
		return false;
	}
	if ((rule = lm_save_state(core, image, (size_t)total, &written)) != LM_STATE_OK) {
		snprintf(error, size, "the state is not saved: %s", lm_state_rule_name(rule));
		free(image);
		return false;
	}
	ok = lm_write_private(path, image, written);
	free(image);
	if (!ok)
		snprintf(error, size, "cannot write %s", path);
	return ok;
}

bool
lm_micro_machine_load_state(lm_micro_machine_t *vm, const char *path, char *error, size_t size)
{
	lm_file_bytes_t file;
	bool ok;

	if (!lm_read_file(path, lm_micro_machine_state_limit(vm), &file)) {
		snprintf(error, size, "cannot read the state image %s, or it is larger than this machine's", path);
		return false;
	}
	ok = lm_micro_machine_load_image(vm, file.bytes, file.size, path, error, size);
	free(file.bytes);
	return ok;
}

bool
lm_micro_machine_load_image(lm_micro_machine_t *vm, const uint8_t *image, size_t image_size, const char *name,
                            char *error, size_t size)
{
	lm_state_core_t *core = lm_micro_machine_core(vm, error, size);
	lm_state_rule_t rule;

	if (core == NULL)
		return false;
	if (vm->peer != NULL) {
		snprintf(error, size, "%s: a state image is loaded before the peer is attached", name);
		return false;
	}
	rule = lm_load_state(core, image, image_size, lm_micro_machine_state_limit(vm), vm->prom,
	                     LM_CADR_PROM_IMAGE_BYTES, NULL, 0, NULL, 0);
	if (rule != LM_STATE_OK) {
		snprintf(error, size, "%s: the state image is refused: %s (rule %s)", name, lm_state_rule_words(rule),
		         lm_state_rule_name(rule));
		return false;
	}
	/* The load set the log's position to the image's count, which a replayed log must fit. */
	return vm->log == NULL || log_fits(vm, error, size);
}

void
lm_micro_machine_discard_overlay(lm_micro_machine_t *vm)
{
	(void)vm;
	(void)lm_disk_reset_overlay(0, false);
}

const char *
lm_state_rule_words(lm_state_rule_t rule)
{
	switch (rule) {
	case LM_STATE_F1: return "not a state image: too short, or not the size its header gives";
	case LM_STATE_F2: return "not a state image: larger than any state image";
	case LM_STATE_F3: return "not a state image: it does not start with LMSTATE";
	case LM_STATE_F4: return "a state image of another version";
	case LM_STATE_PROM_OTHER: return "a state image saved with another PROM";
	case LM_STATE_IMEM_MISSING:
	case LM_STATE_DMEM_MISSING: return "a state image without the microload, which this machine does not supply";
	case LM_STATE_IMEM_OTHER:
	case LM_STATE_DMEM_OTHER: return "a state image saved with another microload";
	case LM_STATE_FRAMES_OTHER: return "a state image of a machine with another memory size";
	case LM_STATE_DISK_OTHER: return "a state image saved against another disk";
	case LM_STATE_OVERLAY_GENERATION:
	case LM_STATE_OVERLAY_CAPACITY:
	case LM_STATE_OVERLAY_NOT_EMPTY: return "a state image whose disk changes this machine cannot take";
	default: break;
	}
	switch (lm_state_rule_name(rule)[0]) {
	case 'F': return "a damaged state image: its sections are malformed";
	case 'D': return "a damaged state image: its digest does not match";
	case 'L':
	case 'R':
	case 'W': return "a damaged state image: a section has a wrong length or field";
	case 'I': return "a state image of another machine: its profile, disk or PROM differs";
	case 'C': return "a damaged state image: its processor state is inconsistent";
	case 'M': return "a damaged state image: its microload is missing or does not match";
	case 'P': return "a damaged state image: its memory section is invalid";
	case 'K': return "a damaged state image: its disk section is invalid";
	case 'V': return "a damaged state image: a device record is invalid";
	default: return "a state image this machine cannot load";
	}
	}
