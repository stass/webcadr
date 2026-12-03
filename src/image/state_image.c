/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The state image reader and writer; see lm/state_image.h for the format
 * and the contract. Reading is three passes over the caller's bytes:
 * frame_sections() locates the six payloads using only the framing, the
 * digest is checked, and the decode_* functions check and decode each
 * payload. Records are delivered only after all three succeed.
 */

#include "lm/state_image.h"

#include "../core/profile_id.h"

/* The sections in file order; DEVS is optional (state contract 2.3). */
enum { IDNT, MACH, AMEM, PMEM, DISK, DEVS, END };

static const uint8_t magic[8] = {'L', 'M', 'S', 'T', 'A', 'T', 'E', 0};

static const uint8_t tags[LM_STATE_IMAGE_SECTIONS_DEVS][4] = {
	[IDNT] = {'I', 'D', 'N', 'T'},
	[MACH] = {'M', 'A', 'C', 'H'},
	[AMEM] = {'A', 'M', 'E', 'M'},
	[PMEM] = {'P', 'M', 'E', 'M'},
	[DISK] = {'D', 'I', 'S', 'K'},
	[DEVS] = {'D', 'E', 'V', 'S'},
	[END] = {'E', 'N', 'D', 0},
};

/* The A-memory window's bounds, picked out of the generated window list. */
#define A_LOWEST(name, lowest, limit) \
	+(LM_WINDOW_##name == LM_WINDOW_A_MEMORY ? (lowest) : 0u)
#define A_LIMIT(name, lowest, limit) \
	+(LM_WINDOW_##name == LM_WINDOW_A_MEMORY ? (limit) : 0u)
#define A_WINDOW_LOWEST (0u LM_WINDOWS(A_LOWEST))
#define A_WINDOW_LIMIT (0u LM_WINDOWS(A_LIMIT))

_Static_assert(A_WINDOW_LIMIT - A_WINDOW_LOWEST == LM_STATE_A_WORDS,
    "AMEM holds the whole A-memory window");

/* Payload sizes of the variable sections. */
#define AMEM_HEAD 16u
#define AMEM_BYTES (AMEM_HEAD + 4u * LM_STATE_A_WORDS)
#define PMEM_HEAD 16u
#define FRAME_RECORD (8u + 4u * LM_STATE_FRAME_WORDS)
#define DISK_HEAD 32u
#define BLOCK_RECORD (8u + LM_STATE_BLOCK_BYTES)

/* DEVS's payload offsets, decimal (state contract 2.3). */
#define DEVS_RX_WORDS 48u
#define DEVS_TX_WORDS 560u
#define DEVS_TV 1072u
_Static_assert(DEVS_TX_WORDS == DEVS_RX_WORDS +
    2u * LM_DEVICE_RECORD_BUFFER_SLOTS &&
    DEVS_TV == DEVS_TX_WORDS + 2u * LM_DEVICE_RECORD_BUFFER_SLOTS &&
    LM_DEVICE_RECORD_BYTES == DEVS_TV + 4u * LM_TV_MEMORY_WORDS,
    "the DEVS layout is the contract's");

/* A located section payload. */
typedef struct span {
	size_t at;
	size_t length;
} span_t;

static uint32_t
get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	    (uint32_t)p[3] << 24;
}

static uint64_t
get64(const uint8_t *p)
{
	return (uint64_t)get32(p) | (uint64_t)get32(p + 4) << 32;
}

static void
put32(uint8_t *p, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8u * i));
}

static void
put64(uint8_t *p, uint64_t v)
{
	put32(p, (uint32_t)v);
	put32(p + 4, (uint32_t)(v >> 32));
}

static bool
all_zero(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (p[i] != 0)
			return false;
	return true;
}

static bool
bytes_equal(const uint8_t *a, const uint8_t *b, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

static void
copy_bytes(uint8_t *dst, const uint8_t *src, size_t n)
{
	for (size_t i = 0; i < n; i++)
		dst[i] = src[i];
}

const char *
lm_state_strerror(lm_state_error_t error)
{
	switch (error) {
	case LM_STATE_OK: return "no error";
	case LM_STATE_ESIZE: return "file size does not match the header";
	case LM_STATE_EMAGIC: return "not a state image (bad magic)";
	case LM_STATE_EVERSION: return "unsupported state image version";
	case LM_STATE_ECOUNT: return "section count is not 6";
	case LM_STATE_ETAG: return "section tag out of place";
	case LM_STATE_ETRUNCATED: return "section runs past the end of the file";
	case LM_STATE_ERESERVED: return "nonzero reserved field or padding";
	case LM_STATE_ETRAILING: return "bytes after END";
	case LM_STATE_EDIGEST: return "SHA-256 digest mismatch";
	case LM_STATE_ELENGTH: return "section length disagrees with its content";
	case LM_STATE_EPROFILE: return "image is for another profile";
	case LM_STATE_EGEOMETRY: return "geometry differs from the profile";
	case LM_STATE_EIDENT: return "invalid disk or partition identity";
	case LM_STATE_EFLAGS: return "undefined MACH flag bits";
	case LM_STATE_ETIME: return "invalid virtual time fields";
	case LM_STATE_ESTACK: return "stack pointers out of range or order";
	case LM_STATE_EPC: return "fef is not a FEF pointer or pc is too large";
	case LM_STATE_ESCAN: return "page scan past configured memory";
	case LM_STATE_EMEMORY: return "configured memory size out of range";
	case LM_STATE_EORDER: return "records not in strictly increasing order";
	case LM_STATE_EBOUNDS: return "record number out of range";
	case LM_STATE_EZERO_FRAME: return "all-zero frame recorded in a complete image";
	case LM_STATE_EOVERLAY: return "overlay identifier disagrees with records";
	case LM_STATE_EDEVICES: return "device record version or field out of range";
	case LM_STATE_EPARTIAL: return "partial image for a sink that needs a complete one";
	case LM_STATE_ESINK: return "the sink refused a record";
	case LM_STATE_ESOURCE: return "the source failed to supply a record";
	case LM_STATE_ECAPACITY: return "output buffer too small";
	}
	return "unknown error";
}

/*
 * Locates the section payloads from the framing alone: header fields, the
 * count (6, or 7 with DEVS), tags in order, lengths inside the file, zero
 * reserved fields and padding, and END as the last byte. An absent DEVS
 * is left an empty span and *has_devs false.
 */
static lm_state_error_t
frame_sections(const uint8_t *b, size_t size, span_t spans[], bool *has_devs)
{
	size_t at = LM_STATE_IMAGE_HEADER_BYTES;
	uint32_t count;

	if (size < LM_STATE_IMAGE_HEADER_BYTES)
		return LM_STATE_ESIZE;
	if (!bytes_equal(b, magic, sizeof magic))
		return LM_STATE_EMAGIC;
	if (get32(b + 8) != LM_STATE_IMAGE_VERSION)
		return LM_STATE_EVERSION;
	count = get32(b + 12);
	if (count != LM_STATE_IMAGE_SECTIONS &&
	    count != LM_STATE_IMAGE_SECTIONS_DEVS)
		return LM_STATE_ECOUNT;
	*has_devs = count == LM_STATE_IMAGE_SECTIONS_DEVS;
	spans[DEVS] = (span_t){0, 0};
	if (get64(b + 16) != (uint64_t)size)
		return LM_STATE_ESIZE;
	if (get64(b + 24) != 0)
		return LM_STATE_ERESERVED;
	for (unsigned i = 0; i < LM_STATE_IMAGE_SECTIONS_DEVS; i++) {
		uint64_t length, padded;
		size_t room;

		if (i == DEVS && !*has_devs)
			continue;
		if (size - at < LM_STATE_SECTION_HEADER_BYTES)
			return LM_STATE_ETRUNCATED;
		if (!bytes_equal(b + at, tags[i], 4))
			return LM_STATE_ETAG;
		if (get32(b + at + 4) != 0)
			return LM_STATE_ERESERVED;
		length = get64(b + at + 8);
		at += LM_STATE_SECTION_HEADER_BYTES;
		room = size - at;
		/* length <= room < 2^64 - 16, so padding cannot overflow. */
		if (length > room)
			return LM_STATE_ETRUNCATED;
		padded = (length + 7u) & ~(uint64_t)7u;
		if (padded > room)
			return LM_STATE_ETRUNCATED;
		if (!all_zero(b + at + (size_t)length, (size_t)(padded - length)))
			return LM_STATE_ERESERVED;
		spans[i] = (span_t){at, (size_t)length};
		at += (size_t)padded;
	}
	return at == size ? LM_STATE_OK : LM_STATE_ETRAILING;
}

/* Printable ASCII, NUL-padded, at least one character. */
static bool
valid_name(const uint8_t *p, size_t n)
{
	size_t len = 0;

	while (len < n && p[len] >= 0x20 && p[len] < 0x7f)
		len++;
	return len > 0 && all_zero(p + len, n - len);
}

static bool
profile_matches(const uint8_t name[LM_STATE_PROFILE_BYTES])
{
	static const char profile[] = LM_PROFILE_NAME;

	_Static_assert(sizeof profile <= LM_STATE_PROFILE_BYTES,
	    "the profile name fits IDNT");
	return bytes_equal(name, (const uint8_t *)profile, sizeof profile - 1) &&
	    all_zero(name + sizeof profile - 1,
		LM_STATE_PROFILE_BYTES - (sizeof profile - 1));
}

static lm_state_error_t
decode_partition(const uint8_t *p, uint32_t disk_blocks,
    lm_state_partition_t *out)
{
	copy_bytes(out->name, p, LM_STATE_NAME_BYTES);
	out->first = get32(p + 4);
	out->blocks = get32(p + 8);
	copy_bytes(out->sha256, p + 16, LM_SHA256_BYTES);
	if (get32(p + 12) != 0)
		return LM_STATE_ERESERVED;
	if (!valid_name(out->name, LM_STATE_NAME_BYTES) ||
	    (uint64_t)out->first + out->blocks > disk_blocks)
		return LM_STATE_EIDENT;
	return LM_STATE_OK;
}

static lm_state_error_t
decode_ident(const uint8_t *p, size_t length, lm_state_ident_t *out)
{
	lm_state_error_t e;

	if (length != LM_STATE_IDNT_BYTES)
		return LM_STATE_ELENGTH;
	copy_bytes(out->profile, p, LM_STATE_PROFILE_BYTES);
	out->microcode_version = get32(p + 16);
	out->block_bytes = get32(p + 20);
	out->disk_blocks = get32(p + 24);
	copy_bytes(out->disk_sha256, p + 32, LM_SHA256_BYTES);
	if (!profile_matches(out->profile))
		return LM_STATE_EPROFILE;
	if (out->block_bytes != LM_STATE_BLOCK_BYTES)
		return LM_STATE_EGEOMETRY;
	if (get32(p + 28) != 0)
		return LM_STATE_ERESERVED;
	if (out->disk_blocks == 0 || out->disk_blocks > LM_STATE_MAX_DISK_BLOCKS)
		return LM_STATE_EIDENT;
	if ((e = decode_partition(p + 64, out->disk_blocks, &out->band)) != 0)
		return e;
	return decode_partition(p + 112, out->disk_blocks, &out->microload);
}

static void
get_words(const uint8_t *p, lm_q_t *out, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++)
		out[i] = get32(p + 4 * i);
}

static void
put_words(uint8_t *p, const lm_q_t *words, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++)
		put32(p + 4 * i, words[i]);
}

/*
 * The time rules of docs/state-contract.md 2.2. Without deterministic time
 * every time field is zero. With it, vtime counts every instruction, the
 * next tick is the first multiple of the tick period after vtime, and an
 * armed timer is still ahead: the boundary's delivery has run, so whatever
 * was due has fired. The differences are taken after the comparisons, so
 * nothing wraps.
 */
static bool
time_valid(const lm_state_mach_t *m)
{
	if ((m->flags & LM_STATE_FLAG_DETERMINISTIC) == 0)
		return m->vtime == 0 && m->next_tick == 0 && m->timer_due == 0 &&
		    m->events_delivered == 0;
	return m->vtime >= m->icount && m->next_tick > m->vtime &&
	    m->next_tick - m->vtime <= LM_STATE_TICK_US &&
	    m->next_tick % LM_STATE_TICK_US == 0 &&
	    (m->timer_due == 0 || m->timer_due > m->vtime);
}

/* The stack pointers are 24-bit addresses with ap <= ipmark <= sp. */
static bool
stack_valid(const lm_state_mach_t *m)
{
	return ((m->ap | m->ipmark | m->sp | m->sb) & ~LM_STATE_ADDRESS_MASK) ==
	    0 && m->ap <= m->ipmark && m->ipmark <= m->sp;
}

/* MACH alone; the frame scans need PMEM and are checked after it. */
static lm_state_error_t
decode_mach(const uint8_t *p, size_t length, lm_state_mach_t *out)
{
	if (length != LM_STATE_MACH_BYTES)
		return LM_STATE_ELENGTH;
	out->icount = get64(p);
	out->vtime = get64(p + 8);
	out->next_tick = get64(p + 16);
	out->timer_due = get64(p + 24);
	out->events_delivered = get64(p + 32);
	out->flags = get32(p + 40);
	out->fef = get32(p + 44);
	out->pc = get32(p + 48);
	out->ap = get32(p + 52);
	out->ipmark = get32(p + 56);
	out->sp = get32(p + 60);
	out->sb = get32(p + 64);
	out->t = get32(p + 68);
	out->trap_ap_level = get32(p + 72);
	out->processor_flags = get32(p + 76);
	get_words(p + 80, out->scons_cache, LM_STATE_CONS_CACHE_WORDS);
	get_words(p + 100, out->lcons_cache, LM_STATE_CONS_CACHE_WORDS);
	out->findcore_scan = get32(p + 120);
	out->aging_scan = get32(p + 124);
	get_words(p + 128, out->scav, LM_STATE_SCAV_WORDS);
	out->tv_clock_counter = get32(p + 152);
	out->bus_status = get32(p + 156);
	if ((out->flags & ~(LM_STATE_FLAG_DETERMINISTIC |
	    LM_STATE_FLAG_PARTIAL)) != 0 ||
	    (out->processor_flags & ~LM_STATE_PROCESSOR_SB_REQUEST) != 0)
		return LM_STATE_EFLAGS;
	if (!time_valid(out))
		return LM_STATE_ETIME;
	if (!stack_valid(out))
		return LM_STATE_ESTACK;
	/* That pc lies inside the FEF is the fetch check (design.md 4.5). */
	if (lm_q_data_type(out->fef) != LM_DTP_FEF_POINTER ||
	    (lm_q_pointer(out->fef) & ~LM_STATE_ADDRESS_MASK) != 0 ||
	    out->pc >= LM_STATE_PC_LIMIT)
		return LM_STATE_EPC;
	return LM_STATE_OK;
}

static lm_state_error_t
decode_amem(const uint8_t *p, size_t length, lm_state_image_t *out)
{
	if (length < AMEM_HEAD)
		return LM_STATE_ELENGTH;
	if (get32(p) != A_WINDOW_LOWEST || get32(p + 4) != LM_STATE_A_WORDS)
		return LM_STATE_EGEOMETRY;
	if (get32(p + 8) != 0 || get32(p + 12) != 0)
		return LM_STATE_ERESERVED;
	if (length != AMEM_BYTES)
		return LM_STATE_ELENGTH;
	get_words(p + AMEM_HEAD, out->a_memory, LM_STATE_A_WORDS);
	return LM_STATE_OK;
}

static lm_state_error_t
decode_pmem(const uint8_t *p, size_t length, bool partial,
    lm_state_image_t *out)
{
	if (length < PMEM_HEAD)
		return LM_STATE_ELENGTH;
	if (get32(p) != LM_STATE_FRAME_WORDS)
		return LM_STATE_EGEOMETRY;
	out->configured_frames = get32(p + 4);
	out->frames_recorded = get32(p + 8);
	if (get32(p + 12) != 0)
		return LM_STATE_ERESERVED;
	if (out->configured_frames == 0 ||
	    out->configured_frames > LM_STATE_MAX_FRAMES)
		return LM_STATE_EMEMORY;
	if (length != PMEM_HEAD + (uint64_t)out->frames_recorded * FRAME_RECORD)
		return LM_STATE_ELENGTH;
	p += PMEM_HEAD;
	for (uint32_t i = 0; i < out->frames_recorded; i++, p += FRAME_RECORD) {
		uint32_t frame = get32(p);

		if (i > 0 && frame <= get32(p - FRAME_RECORD))
			return LM_STATE_EORDER;
		if (frame >= out->configured_frames)
			return LM_STATE_EBOUNDS;
		if (get32(p + 4) != 0)
			return LM_STATE_ERESERVED;
		/* A partial image records every present frame, zero or not. */
		if (!partial && all_zero(p + 8, FRAME_RECORD - 8u))
			return LM_STATE_EZERO_FRAME;
	}
	return LM_STATE_OK;
}

static lm_state_error_t
decode_disk(const uint8_t *p, size_t length, uint32_t disk_blocks,
    bool partial, lm_state_image_t *out)
{
	if (length < DISK_HEAD)
		return LM_STATE_ELENGTH;
	if (get32(p) != LM_STATE_BLOCK_BYTES)
		return LM_STATE_EGEOMETRY;
	out->blocks_recorded = get32(p + 4);
	out->write_generation = get64(p + 8);
	copy_bytes(out->overlay, p + 16, LM_STATE_OVERLAY_BYTES);
	if (length != DISK_HEAD + (uint64_t)out->blocks_recorded * BLOCK_RECORD)
		return LM_STATE_ELENGTH;
	/*
	 * A zero identifier means the records are every block written, each
	 * written at least once, or in a partial image the present blocks;
	 * otherwise the host's overlay holds them and none is recorded, which
	 * a partial image cannot say.
	 */
	if (all_zero(out->overlay, LM_STATE_OVERLAY_BYTES) ?
	    out->write_generation < out->blocks_recorded :
	    out->blocks_recorded != 0 || partial)
		return LM_STATE_EOVERLAY;
	p += DISK_HEAD;
	for (uint32_t i = 0; i < out->blocks_recorded; i++, p += BLOCK_RECORD) {
		uint32_t block = get32(p);

		if (i > 0 && block <= get32(p - BLOCK_RECORD))
			return LM_STATE_EORDER;
		if (block >= disk_blocks)
			return LM_STATE_EBOUNDS;
		if (get32(p + 4) != 0)
			return LM_STATE_ERESERVED;
	}
	return LM_STATE_OK;
}

/* Zeroes a record in place: it is too large for a compound literal on a
 * small stack. */
static void
clear_devices(lm_device_record_t *r)
{
	uint8_t *p = (uint8_t *)r;

	for (size_t i = 0; i < sizeof *r; i++)
		p[i] = 0;
}

static void
get_buffer(const uint8_t *p, uint16_t *out)
{
	for (uint32_t i = 0; i < LM_DEVICE_RECORD_BUFFER_SLOTS; i++)
		out[i] = (uint16_t)(p[2 * i] | p[2 * i + 1] << 8);
}

/*
 * DEVS, record version 1, decoded and then checked against the contract's
 * table (lm_device_record_valid), which also wants each buffer zero from
 * its length on, so that a device state has one encoding. A later record
 * version has its own length, so the version is checked first.
 */
static lm_state_error_t
decode_devs(const uint8_t *p, size_t length, lm_device_record_t *out)
{
	if (length < 4 || get32(p) != LM_DEVICE_RECORD_VERSION)
		return LM_STATE_EDEVICES;
	if (length != LM_DEVICE_RECORD_BYTES)
		return LM_STATE_ELENGTH;
	if (get32(p + 44) != 0)
		return LM_STATE_ERESERVED;
	out->tv_control = get32(p + 4);
	out->iob_csr = get32(p + 8);
	out->mouse[0] = get32(p + 12);
	out->mouse[1] = get32(p + 16);
	out->chaos_address = get32(p + 20);
	out->chaos_enables = get32(p + 24);
	out->rx_len = get32(p + 28);
	out->rx_next = get32(p + 32);
	out->tx_len = get32(p + 36);
	out->clock_latch = get32(p + 40);
	get_buffer(p + DEVS_RX_WORDS, out->rx_words);
	get_buffer(p + DEVS_TX_WORDS, out->tx_words);
	get_words(p + DEVS_TV, out->tv, LM_TV_MEMORY_WORDS);
	return lm_device_record_valid(out) ? LM_STATE_OK : LM_STATE_EDEVICES;
}

/* Hands the validated records to the sink. */
static lm_state_error_t
deliver(const uint8_t *b, const span_t spans[], const lm_state_image_t *image,
    const lm_state_sink_t *sink)
{
	const uint8_t *p;

	if (sink->begin != NULL && !sink->begin(sink->ctx, image))
		return LM_STATE_ESINK;
	p = b + spans[PMEM].at + PMEM_HEAD;
	for (uint32_t i = 0; sink->frame != NULL && i < image->frames_recorded;
	    i++, p += FRAME_RECORD) {
		lm_q_t words[LM_STATE_FRAME_WORDS];

		for (uint32_t w = 0; w < LM_STATE_FRAME_WORDS; w++)
			words[w] = get32(p + 8 + 4 * w);
		if (!sink->frame(sink->ctx, get32(p), words))
			return LM_STATE_ESINK;
	}
	p = b + spans[DISK].at + DISK_HEAD;
	for (uint32_t i = 0; sink->block != NULL && i < image->blocks_recorded;
	    i++, p += BLOCK_RECORD)
		if (!sink->block(sink->ctx, get32(p), p + 8))
			return LM_STATE_ESINK;
	return LM_STATE_OK;
}

lm_state_error_t
lm_state_image_read(const uint8_t *bytes, size_t size, lm_state_image_t *image,
    const lm_state_sink_t *sink)
{
	span_t spans[LM_STATE_IMAGE_SECTIONS_DEVS];
	uint8_t digest[LM_SHA256_BYTES];
	lm_state_error_t e;
	bool has_devs;

	if ((e = frame_sections(bytes, size, spans, &has_devs)) != LM_STATE_OK)
		return e;
	if (spans[END].length != LM_SHA256_BYTES)
		return LM_STATE_ELENGTH;
	lm_sha256(bytes, spans[END].at - LM_STATE_SECTION_HEADER_BYTES, digest);
	if (!bytes_equal(digest, bytes + spans[END].at, LM_SHA256_BYTES))
		return LM_STATE_EDIGEST;

	if ((e = decode_ident(bytes + spans[IDNT].at, spans[IDNT].length,
	    &image->ident)) != LM_STATE_OK ||
	    (e = decode_mach(bytes + spans[MACH].at, spans[MACH].length,
	    &image->mach)) != LM_STATE_OK ||
	    (e = decode_amem(bytes + spans[AMEM].at, spans[AMEM].length,
	    image)) != LM_STATE_OK ||
	    (e = decode_pmem(bytes + spans[PMEM].at, spans[PMEM].length,
	    lm_state_image_partial(image), image)) != LM_STATE_OK ||
	    (e = decode_disk(bytes + spans[DISK].at, spans[DISK].length,
	    image->ident.disk_blocks, lm_state_image_partial(image),
	    image)) != LM_STATE_OK)
		return e;
	image->has_devices = has_devs;
	clear_devices(&image->devices);
	if (has_devs && (e = decode_devs(bytes + spans[DEVS].at,
	    spans[DEVS].length, &image->devices)) != LM_STATE_OK)
		return e;
	/*
	 * A scan may equal the frame count: the replacement scan stores the
	 * frame after the one it found and wraps only when it next runs.
	 */
	if (image->mach.findcore_scan > image->configured_frames ||
	    image->mach.aging_scan > image->configured_frames)
		return LM_STATE_ESCAN;
	if (sink == NULL)
		return LM_STATE_OK;
	if (lm_state_image_partial(image) && !sink->partial)
		return LM_STATE_EPARTIAL;
	return deliver(bytes, spans, image, sink);
}

static bool
store_begin(void *ctx, const lm_state_image_t *image)
{
	(void)ctx;
	if (lm_state_image_partial(image))
		return lm_mem_init_partial(image->configured_frames) == LM_MEM_OK;
	return lm_mem_init(image->configured_frames) == LM_MEM_OK;
}

static bool
store_frame(void *ctx, uint32_t frame, const lm_q_t words[LM_STATE_FRAME_WORDS])
{
	(void)ctx;
	return lm_mem_load_frame(frame, words) == LM_MEM_OK;
}

const lm_state_sink_t lm_state_store_sink = {
	.begin = store_begin,
	.frame = store_frame,
	.partial = true,
};

uint64_t
lm_state_image_size(const lm_state_image_t *image)
{
	return LM_STATE_IMAGE_HEADER_BYTES +
	    LM_STATE_IMAGE_SECTIONS * LM_STATE_SECTION_HEADER_BYTES +
	    LM_STATE_IDNT_BYTES + LM_STATE_MACH_BYTES + AMEM_BYTES +
	    PMEM_HEAD + (uint64_t)image->frames_recorded * FRAME_RECORD +
	    DISK_HEAD + (uint64_t)image->blocks_recorded * BLOCK_RECORD +
	    (image->has_devices ?
	    LM_STATE_SECTION_HEADER_BYTES + LM_DEVICE_RECORD_BYTES : 0u) +
	    LM_SHA256_BYTES;
}

/*
 * Every payload the writer emits is a multiple of 8 bytes long, so it
 * writes no padding.
 */
_Static_assert(LM_STATE_IDNT_BYTES % 8 == 0 && LM_STATE_MACH_BYTES % 8 == 0 &&
    AMEM_BYTES % 8 == 0 && PMEM_HEAD % 8 == 0 && FRAME_RECORD % 8 == 0 &&
    DISK_HEAD % 8 == 0 && BLOCK_RECORD % 8 == 0 &&
	    LM_DEVICE_RECORD_BYTES % 8 == 0 && LM_SHA256_BYTES % 8 == 0,
    "the payloads need no padding");

/* Writes a section header at p and returns the payload's address. */
static uint8_t *
put_section(uint8_t *p, unsigned section, uint64_t length)
{
	copy_bytes(p, tags[section], 4);
	put32(p + 4, 0);
	put64(p + 8, length);
	return p + LM_STATE_SECTION_HEADER_BYTES;
}

static void
put_partition(uint8_t *p, const lm_state_partition_t *part)
{
	copy_bytes(p, part->name, LM_STATE_NAME_BYTES);
	put32(p + 4, part->first);
	put32(p + 8, part->blocks);
	put32(p + 12, 0);
	copy_bytes(p + 16, part->sha256, LM_SHA256_BYTES);
}

static uint8_t *
put_ident(uint8_t *p, const lm_state_ident_t *id)
{
	p = put_section(p, IDNT, LM_STATE_IDNT_BYTES);
	copy_bytes(p, id->profile, LM_STATE_PROFILE_BYTES);
	put32(p + 16, id->microcode_version);
	put32(p + 20, id->block_bytes);
	put32(p + 24, id->disk_blocks);
	put32(p + 28, 0);
	copy_bytes(p + 32, id->disk_sha256, LM_SHA256_BYTES);
	put_partition(p + 64, &id->band);
	put_partition(p + 112, &id->microload);
	return p + LM_STATE_IDNT_BYTES;
}

static uint8_t *
put_mach(uint8_t *p, const lm_state_mach_t *m)
{
	p = put_section(p, MACH, LM_STATE_MACH_BYTES);
	put64(p, m->icount);
	put64(p + 8, m->vtime);
	put64(p + 16, m->next_tick);
	put64(p + 24, m->timer_due);
	put64(p + 32, m->events_delivered);
	put32(p + 40, m->flags);
	put32(p + 44, m->fef);
	put32(p + 48, m->pc);
	put32(p + 52, m->ap);
	put32(p + 56, m->ipmark);
	put32(p + 60, m->sp);
	put32(p + 64, m->sb);
	put32(p + 68, m->t);
	put32(p + 72, m->trap_ap_level);
	put32(p + 76, m->processor_flags);
	put_words(p + 80, m->scons_cache, LM_STATE_CONS_CACHE_WORDS);
	put_words(p + 100, m->lcons_cache, LM_STATE_CONS_CACHE_WORDS);
	put32(p + 120, m->findcore_scan);
	put32(p + 124, m->aging_scan);
	put_words(p + 128, m->scav, LM_STATE_SCAV_WORDS);
	put32(p + 152, m->tv_clock_counter);
	put32(p + 156, m->bus_status);
	return p + LM_STATE_MACH_BYTES;
}

static uint8_t *
put_amem(uint8_t *p, const lm_state_image_t *image)
{
	p = put_section(p, AMEM, AMEM_BYTES);
	put32(p, A_WINDOW_LOWEST);
	put32(p + 4, LM_STATE_A_WORDS);
	put32(p + 8, 0);
	put32(p + 12, 0);
	put_words(p + AMEM_HEAD, image->a_memory, LM_STATE_A_WORDS);
	return p + AMEM_BYTES;
}

static uint8_t *
put_pmem(uint8_t *p, const lm_state_image_t *image,
    const lm_state_source_t *source)
{
	p = put_section(p, PMEM,
	    PMEM_HEAD + (uint64_t)image->frames_recorded * FRAME_RECORD);
	put32(p, LM_STATE_FRAME_WORDS);
	put32(p + 4, image->configured_frames);
	put32(p + 8, image->frames_recorded);
	put32(p + 12, 0);
	p += PMEM_HEAD;
	for (uint32_t i = 0; i < image->frames_recorded; i++) {
		/* Zeroed, so a source that fills less emits no stale bytes. */
		lm_q_t words[LM_STATE_FRAME_WORDS] = {0};
		uint32_t frame = 0;

		if (source == NULL || source->frame == NULL ||
		    !source->frame(source->ctx, i, &frame, words))
			return NULL;
		put32(p, frame);
		put32(p + 4, 0);
		p += 8;
		for (uint32_t w = 0; w < LM_STATE_FRAME_WORDS; w++, p += 4)
			put32(p, words[w]);
	}
	return p;
}

static uint8_t *
put_disk(uint8_t *p, const lm_state_image_t *image,
    const lm_state_source_t *source)
{
	p = put_section(p, DISK,
	    DISK_HEAD + (uint64_t)image->blocks_recorded * BLOCK_RECORD);
	put32(p, LM_STATE_BLOCK_BYTES);
	put32(p + 4, image->blocks_recorded);
	put64(p + 8, image->write_generation);
	copy_bytes(p + 16, image->overlay, LM_STATE_OVERLAY_BYTES);
	p += DISK_HEAD;
	for (uint32_t i = 0; i < image->blocks_recorded; i++) {
		uint32_t block = 0;

		for (uint32_t b = 0; b < BLOCK_RECORD; b++)
			p[b] = 0;
		if (source == NULL || source->block == NULL ||
		    !source->block(source->ctx, i, &block, p + 8))
			return NULL;
		put32(p, block);
		put32(p + 4, 0);
		p += BLOCK_RECORD;
	}
	return p;
}

static void
put_buffer(uint8_t *p, const uint16_t *words)
{
	for (uint32_t i = 0; i < LM_DEVICE_RECORD_BUFFER_SLOTS; i++) {
		p[2 * i] = (uint8_t)words[i];
		p[2 * i + 1] = (uint8_t)(words[i] >> 8);
	}
}

static uint8_t *
put_devs(uint8_t *p, const lm_device_record_t *r)
{
	p = put_section(p, DEVS, LM_DEVICE_RECORD_BYTES);
	put32(p, LM_DEVICE_RECORD_VERSION);
	put32(p + 4, r->tv_control);
	put32(p + 8, r->iob_csr);
	put32(p + 12, r->mouse[0]);
	put32(p + 16, r->mouse[1]);
	put32(p + 20, r->chaos_address);
	put32(p + 24, r->chaos_enables);
	put32(p + 28, r->rx_len);
	put32(p + 32, r->rx_next);
	put32(p + 36, r->tx_len);
	put32(p + 40, r->clock_latch);
	put32(p + 44, 0);
	put_buffer(p + DEVS_RX_WORDS, r->rx_words);
	put_buffer(p + DEVS_TX_WORDS, r->tx_words);
	put_words(p + DEVS_TV, r->tv, LM_TV_MEMORY_WORDS);
	return p + LM_DEVICE_RECORD_BYTES;
}

lm_state_error_t
lm_state_image_write(const lm_state_image_t *image,
    const lm_state_source_t *source, uint8_t *out, size_t capacity,
    size_t *size)
{
	uint64_t total = lm_state_image_size(image);
	/* The read-back's decoded image is too large for a small stack, so
	 * it is static: the writer is not reentrant. */
	static lm_state_image_t check;
	lm_state_error_t e;
	uint8_t *p = out;

	if (total > capacity)
		return LM_STATE_ECAPACITY;
	copy_bytes(p, magic, sizeof magic);
	put32(p + 8, LM_STATE_IMAGE_VERSION);
	put32(p + 12, image->has_devices ? LM_STATE_IMAGE_SECTIONS_DEVS :
	    LM_STATE_IMAGE_SECTIONS);
	put64(p + 16, total);
	put64(p + 24, 0);
	p = put_ident(p + LM_STATE_IMAGE_HEADER_BYTES, &image->ident);
	p = put_mach(p, &image->mach);
	p = put_amem(p, image);
	if ((p = put_pmem(p, image, source)) == NULL ||
	    (p = put_disk(p, image, source)) == NULL)
		return LM_STATE_ESOURCE;
	if (image->has_devices)
		p = put_devs(p, &image->devices);
	/* END's digest covers every byte before its section header. */
	lm_sha256(out, (size_t)(p - out),
	    put_section(p, END, LM_SHA256_BYTES));
	if ((e = lm_state_image_read(out, (size_t)total, &check, NULL)) ==
	    LM_STATE_OK)
		*size = (size_t)total;
	return e;
}
