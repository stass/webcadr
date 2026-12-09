/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The Wasm core's interface to its host. Every function the module exports
 * is defined here, and every host function it imports is declared here with
 * import_module/import_name attributes and listed in
 * src/host/wasm-imports.txt, which `make check` compares with the module's
 * import section. The module also exports its linear memory as "memory";
 * docs/build.md says why the core owns the memory rather than importing it.
 *
 * One machine per module instance, as lm boot assembles it
 * (tools/lm/micro_machine.c): the reference's configured memory, the
 * PROM, a disk whose read-only base image the host serves block by block
 * through lm_host.disk_read, an in-memory write overlay of a capacity the
 * host chooses, the IOB, TV and Chaosnet devices, and deterministic time
 * with a replayed event log, or interactive time with the host's input
 * between slices (lm_set_interactive), with the Chaosnet peer serving the
 * release pack fetched on demand (lm_peer_attach; docs/chaosnet-peer.md
 * 6.5), the user's uploads (lm_upload) and the host's download sink
 * (lm_host.download_*). docs/build.md, The Wasm machine interface,
 * lists the exports and how a host drives them.
 *
 * Memory comes from a bump allocator over memory.grow and is never freed:
 * a machine lives as long as its instance. Fresh linear memory is zero,
 * so every buffer the host can read (the state image, the screen) is
 * defined in every byte before the core writes it. The host owns the
 * whole linear memory and is trusted with it; what is checked here is
 * what the host passes as data (the PROM image, the disk's contents, the
 * event log, the pack's index and fetched bytes, the uploads), which the core validates as it does natively, and that
 * every range the host names lies inside the memory.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/address_layout.h"
#include "lm/cadr.h"
#include "lm/cadr_chaos.h"
#include "lm/cadr_disk.h"
#include "lm/cadr_iob.h"
#include "lm/cadr_memory.h"
#include "lm/cadr_tv.h"
#include "lm/core.h"
#include "lm/disk_overlay.h"
#include "lm/disk.h"
#include "lm/events.h"
#include "lm/pack.h"
#include "lm/peer.h"
#include "lm/sink.h"
#include "lm/observe.h"
#include "lm/state_core.h"
#include "lm/t1_abi.h"
#include "lm/upload.h"

#define LM_WASM_EXPORT(name) __attribute__((export_name(name)))
#define LM_WASM_IMPORT(module, name) __attribute__((import_module(module), import_name(name)))

/*
 * The host's read of the base disk image: `count` blocks of
 * LM_DISK_BLOCK_BYTES from block `block` into the memory at `dst`.
 * Returns 0 only after filling all of them, and nonzero on failure; it
 * never throws or calls into the module. The core asks only for
 * blocks below the count lm_create was given.
 */
LM_WASM_IMPORT("lm_host", "disk_read")
int32_t lm_host_disk_read(uint32_t block, uint32_t count, void *dst);

/*
 * The host's time of day for the interactive peer's TIME answer and file
 * dates: seconds since 1970-01-01 00:00 GMT. It never throws or calls into
 * the module; a negative value is taken as 0.
 */
LM_WASM_IMPORT("lm_host", "time_of_day")
int64_t lm_host_time_of_day(void);

/*
 * The browser's download sink (docs/chaosnet-peer.md 6.4; lm/sink.h),
 * which the peer calls only inside lm_run. download_begin answers a
 * nonzero handle for a new file named by the name_len bytes at name, in
 * lm_sink_mode_t mode, or 0 to refuse it. download_append copies the
 * count bytes at bytes into the file and answers nonzero, or 0 to refuse
 * them. download_finish hands over a complete file and download_discard
 * drops one; the handle is dead after either. None throws or calls into
 * the module.
 */
LM_WASM_IMPORT("lm_host", "download_begin")
uint32_t lm_host_download_begin(const char *name, uint32_t name_len, uint32_t mode);
LM_WASM_IMPORT("lm_host", "download_append")
uint32_t lm_host_download_append(uint32_t file, const uint8_t *bytes, uint32_t count);
LM_WASM_IMPORT("lm_host", "download_finish")
void lm_host_download_finish(uint32_t file);
LM_WASM_IMPORT("lm_host", "download_discard")
void lm_host_download_discard(uint32_t file);

LM_WASM_EXPORT("lm_version") const char *lm_wasm_version(void);
LM_WASM_EXPORT("lm_selftest") int lm_wasm_selftest(void);
LM_WASM_EXPORT("lm_alloc") void *lm_wasm_alloc(size_t size);
LM_WASM_EXPORT("lm_error") const char *lm_wasm_error(void);
LM_WASM_EXPORT("lm_create")
bool lm_wasm_create(const uint8_t *prom, size_t prom_size, uint32_t disk_blocks, const uint8_t *log,
                    size_t log_size, uint32_t overlay_blocks, uint64_t write_generation);
LM_WASM_EXPORT("lm_run") int32_t lm_wasm_run(uint64_t steps, uint64_t boundary);
LM_WASM_EXPORT("lm_digest") uint64_t lm_wasm_digest(void);
LM_WASM_EXPORT("lm_digest_records") uint64_t lm_wasm_digest_records(void);
LM_WASM_EXPORT("lm_steps") uint64_t lm_wasm_steps(void);
LM_WASM_EXPORT("lm_icount") uint64_t lm_wasm_icount(void);
LM_WASM_EXPORT("lm_vtime") uint64_t lm_wasm_vtime(void);
LM_WASM_EXPORT("lm_events_delivered") uint64_t lm_wasm_events_delivered(void);
LM_WASM_EXPORT("lm_events_logged") uint64_t lm_wasm_events_logged(void);
LM_WASM_EXPORT("lm_tv_mode") uint32_t lm_wasm_tv_mode(void);
LM_WASM_EXPORT("lm_stop_cause") uint32_t lm_wasm_stop_cause(void);
LM_WASM_EXPORT("lm_stop_upc") uint32_t lm_wasm_stop_upc(void);
LM_WASM_EXPORT("lm_stop_word") uint64_t lm_wasm_stop_word(void);
LM_WASM_EXPORT("lm_save_state") const uint8_t *lm_wasm_save_state(void);
LM_WASM_EXPORT("lm_saved_size") size_t lm_wasm_saved_size(void);
LM_WASM_EXPORT("lm_declare_base") bool lm_wasm_declare_base(const uint8_t *sha256);
LM_WASM_EXPORT("lm_set_overlay") bool lm_wasm_set_overlay(const uint8_t *id);
LM_WASM_EXPORT("lm_load_state") bool lm_wasm_load_state(const uint8_t *image, size_t size);
LM_WASM_EXPORT("lm_screen") const char *lm_wasm_screen(void);
LM_WASM_EXPORT("lm_screen_size") size_t lm_wasm_screen_size(void);
LM_WASM_EXPORT("lm_set_interactive") bool lm_wasm_set_interactive(void);
LM_WASM_EXPORT("lm_advance_time") bool lm_wasm_advance_time(uint64_t vtime);
LM_WASM_EXPORT("lm_offer_key") int32_t lm_wasm_offer_key(uint32_t word);
LM_WASM_EXPORT("lm_mouse") bool lm_wasm_mouse(int32_t dx, int32_t dy, uint32_t switches);
LM_WASM_EXPORT("lm_mouse_observe") const uint32_t *lm_wasm_mouse_observe(void);
LM_WASM_EXPORT("lm_micro_pc") int32_t lm_wasm_micro_pc(void);
LM_WASM_EXPORT("lm_observe") uint32_t lm_wasm_observe(uint32_t parts, uint32_t selected, uint8_t *out,
                                                      uint32_t capacity);
LM_WASM_EXPORT("lm_framebuffer") const uint32_t *lm_wasm_framebuffer(void);
LM_WASM_EXPORT("lm_framebuffer_words") uint32_t lm_wasm_framebuffer_words(void);
LM_WASM_EXPORT("lm_disk_write_generation") uint64_t lm_wasm_disk_write_generation(void);
LM_WASM_EXPORT("lm_disk_take_dirty") uint32_t lm_wasm_disk_take_dirty(uint32_t from);
LM_WASM_EXPORT("lm_disk_overlay_block") const uint8_t *lm_wasm_disk_overlay_block(uint32_t block);
LM_WASM_EXPORT("lm_peer_attach") bool lm_wasm_peer_attach(const uint8_t *index, size_t index_size, uint32_t file_size);
LM_WASM_EXPORT("lm_pack_next_fetch") const uint32_t *lm_wasm_pack_next_fetch(void);
LM_WASM_EXPORT("lm_pack_fetched") int32_t lm_wasm_pack_fetched(uint32_t first);
LM_WASM_EXPORT("lm_pack_fetch_failed") bool lm_wasm_pack_fetch_failed(uint32_t first);
LM_WASM_EXPORT("lm_upload_reserve") uint8_t *lm_wasm_upload_reserve(const char *name, size_t name_len, size_t length);
LM_WASM_EXPORT("lm_upload_add") bool lm_wasm_upload_add(void);
LM_WASM_EXPORT("lm_t1_abi") const uint8_t *lm_wasm_t1_abi(void);
LM_WASM_EXPORT("lm_t1_claim") bool lm_wasm_t1_claim(const uint8_t *digest);
LM_WASM_EXPORT("lm_t1_offer") bool lm_wasm_t1_offer(void);
LM_WASM_EXPORT("lm_t1_retire") int32_t lm_wasm_t1_retire(void);
LM_WASM_EXPORT("lm_t1_state_digest") const uint8_t *lm_wasm_t1_state_digest(void);
LM_WASM_EXPORT("lm_t1_compiled_steps") uint64_t lm_wasm_t1_compiled_steps(void);

/* The reference's memory, 2048K words, as lm boot configures it. */
#define MEMORY_FRAMES 8192u
#define FRAME_WORDS 256u

#define WASM_PAGE_BYTES 65536u

_Static_assert(LM_DISK_BLOCK_BYTES == LM_CADR_DISK_BLOCK_BYTES, "one block size");

/*
 * T1's interface table (docs/design-ucode-compiler.md 6.2) states the
 * offset and width of each machine field compiled code reads or writes;
 * this build is the one compiled code runs against, so a difference from
 * the compiler's layout fails it here.
 */
#define T1_MACHINE_FIELD(name, member, offset, width) \
	_Static_assert(offsetof(lm_cadr_t, member) == (offset) && \
	    sizeof(((lm_cadr_t *)0)->member) == (width), "T1 ABI: machine field " #name);
LM_T1_MACHINE_FIELDS(T1_MACHINE_FIELD)
#undef T1_MACHINE_FIELD
_Static_assert(sizeof(void *) == LM_T1_WORKING_MACHINE_WIDTH && sizeof(void *) == LM_T1_WORKING_OPS_WIDTH,
    "T1 ABI: the working values hold Wasm32 pointers");
_Static_assert(sizeof(void (*)(void)) == LM_T1_OP_ENTRY_BYTES, "T1 ABI: an operation's entry is a function pointer");

typedef struct wasm_machine {
	lm_cadr_t m;
	lm_cadr_measure_t measure;
	lm_cadr_memory_t memory;
	lm_cadr_bus_t bus;
	lm_cadr_disk_t disk;
	lm_cadr_iob_t iob;
	lm_cadr_tv_t tv;
	lm_cadr_chaos_t chaos;
	lm_disk_t base;
	lm_disk_label_t label;
	lm_cadr_event_t *log;
	size_t log_count;
	lm_cadr_stop_t stop;
	lm_cadr_record_digest_t digest;
	/* The machine as a state image sees it; its identity once computed. */
	lm_state_core_t core;
	bool identified;
	/* The last state image saved, in a buffer sized for the largest. */
	uint8_t *image;
	size_t image_capacity;
	size_t image_size;
	/* The last screen dumped. */
	char *screen;
	size_t screen_size;
	/*
	 * The Chaosnet peer, the lazy pack it serves at the root and the upload
	 * store it serves at /upload/ (lm_peer_attach), NULL until attached;
	 * fetches[i] is the fetch lm_pack_next_fetch last handed out headed by
	 * entry i, and fetch_out its words for the host.
	 */
	bool peer_tried;
	lm_peer_t *peer;
	lm_pack_t *pack;
	lm_upload_t *uploads;
	/* The upload lm_upload_reserve checked and allocated, which lm_upload_add adds; length 0 and NULL when none. */
	struct {
		char name[LM_STORE_NAME_MAX];
		size_t name_len;
		uint8_t *bytes;
		size_t length;
		uint64_t mtime;
	} reserved;
	lm_pack_fetch_t *fetches;
	uint32_t fetch_out[5];
} wasm_machine_t;

/* The linker's end of static data; the heap grows from here. */
extern unsigned char __heap_base;

static uintptr_t heap_next;
static wasm_machine_t *vm;
static bool created;
static char error_text[192];
static uint64_t prom_words[LM_CADR_PROM_WORDS];
/* The PROM image lm_create checked, which a load installs again (lm_load_state). */
static uint8_t prom_image[LM_CADR_PROM_IMAGE_BYTES];

/* The linear memory's size in bytes; at most 4 GiB, so 64 bits hold it. */
static uint64_t
memory_bytes(void)
{
	return (uint64_t)__builtin_wasm_memory_size(0) * WASM_PAGE_BYTES;
}

/* Whether [p, p + size) lies inside the linear memory. */
static bool
in_memory(const void *p, size_t size)
{
	return (uint64_t)(uintptr_t)p + size <= memory_bytes();
}

/*
 * `size` bytes aligned to `align` (a power of two), zero since nothing is
 * ever freed; NULL when the memory cannot grow to hold them.
 */
static void *
heap_alloc(size_t size, size_t align)
{
	uint64_t start, end;

	if (heap_next == 0)
		heap_next = (uintptr_t)&__heap_base;
	start = ((uint64_t)heap_next + align - 1u) & ~(uint64_t)(align - 1u);
	end = start + size;
	if (end > UINT32_MAX)
		return NULL;
	if (end > memory_bytes()) {
		uint64_t pages = (end - memory_bytes() + WASM_PAGE_BYTES - 1u) / WASM_PAGE_BYTES;

		if (__builtin_wasm_memory_grow(0, (size_t)pages) == (size_t)-1)
			return NULL;
	}
	heap_next = (uintptr_t)end;
	return (void *)(uintptr_t)start;
}

/* Sets the error text to a, at and b, then ": " and rule, cut to the buffer; returns false. */
static bool
fail_at(const char *a, const char *at, const char *rule)
{
	const char *parts[] = {a, at, ": ", rule};
	size_t n = 0;

	for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
		for (const char *s = parts[i]; *s != '\0' && n < sizeof error_text - 1u; s++)
			error_text[n++] = *s;
	}
	error_text[n] = '\0';
	return false;
}

/* Sets the error text to a followed by b; returns false. */
static bool
fail(const char *a, const char *b)
{
	size_t n = 0;

	for (const char *s = a; *s != '\0' && n < sizeof error_text - 1u; s++)
		error_text[n++] = *s;
	for (const char *s = b; *s != '\0' && n < sizeof error_text - 1u; s++)
		error_text[n++] = *s;
	error_text[n] = '\0';
	return false;
}

/* v in decimal, in out; returns out. */
static const char *
decimal(uint64_t v, char out[21])
{
	char digits[20];
	size_t n = 0, k = 0;

	do {
		digits[n++] = (char)('0' + v % 10u);
		v /= 10u;
	} while (v != 0);
	while (n > 0)
		out[k++] = digits[--n];
	out[k] = '\0';
	return out;
}

/* A 16-bit v in octal, as Chaosnet addresses are written, in out; returns out. */
static const char *
octal16(uint32_t v, char out[7])
{
	size_t k = 6;

	out[k] = '\0';
	do {
		out[--k] = (char)('0' + (v & 7u));
		v >>= 3;
	} while (v != 0 && k > 0);
	return out + k;
}

static int
base_read(void *ctx, uint32_t block, uint32_t count, void *dst)
{
	(void)ctx;
	return lm_host_disk_read(block, count, dst) == 0 ? 0 : 1;
}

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
 * Reads the base's label and attaches the disk with an overlay of
 * overlay_blocks blocks, at most the label's: a guest write that finds it
 * full stops the machine FAULT (design 10.2). The base holds exactly the
 * label's blocks; the controller's geometry is the label's. The disk
 * keeps a write mark per block for the host's write-behind and starts at
 * write_generation, the saved overlay's when the host applied one to the
 * base.
 */
static bool
attach_disk(wasm_machine_t *v, uint32_t disk_blocks, uint32_t overlay_blocks, uint64_t write_generation)
{
	lm_disk_error_t error;
	uint32_t *slots;
	uint32_t *dirty;
	uint8_t(*overlay)[LM_DISK_BLOCK_BYTES];

	v->base = (lm_disk_t){.read = base_read, .blocks = disk_blocks};
	if ((error = lm_disk_read_label(&v->base, &v->label)) != LM_DISK_OK)
		return fail("the disk image's label is refused: ", lm_disk_strerror(error));
	if (disk_blocks != v->label.blocks)
		return fail("the disk image does not hold its geometry's blocks", "");
	if (overlay_blocks == 0 || overlay_blocks > v->label.blocks)
		return fail("the overlay holds from 1 block to the disk's blocks", "");
	slots = heap_alloc((size_t)v->label.blocks * sizeof slots[0], sizeof slots[0]);
	overlay = heap_alloc((size_t)overlay_blocks * LM_DISK_BLOCK_BYTES, 16u);
	dirty = heap_alloc(((size_t)v->label.blocks + 31u) / 32u * sizeof dirty[0], sizeof dirty[0]);
	if (slots == NULL || overlay == NULL || dirty == NULL)
		return fail("out of memory for the disk overlay", "");
	if (write_generation >= UINT64_C(1) << 63)
		return fail("the write generation is not below 2^63", "");
	if (!lm_disk_attach(&(lm_disk_config_t){.label = &v->label,
	                                        .base = &v->base,
	                                        .slots = slots,
	                                        .overlay = overlay,
	                                        .capacity = overlay_blocks,
	                                        .dirty = dirty,
	                                        .write_generation = write_generation}))
		return fail("the disk layer refuses the image", "");
	if (!lm_cadr_disk_init(&v->disk, &v->memory,
	                       &(lm_cadr_disk_store_t){.read = store_read,
	                                               .write = store_write,
	                                               .cylinders = v->label.cylinders,
	                                               .heads = v->label.heads,
	                                               .blocks_per_track = v->label.blocks_per_track,
	                                               .blocks = v->base.blocks}))
		return fail("the disk controller refuses the image's geometry", "");
	return true;
}

/* The log's events and its packets' words, checked whole (lm/events.h); an empty log replays nothing. */
static bool
read_log(wasm_machine_t *v, const uint8_t *bytes, size_t size)
{
	lm_event_log_t log;
	uint32_t *words = NULL;
	uint64_t at;
	const char *rule;
	char number[21];

	/* The reader refuses a log over 64 MB, which bounds both arrays (lm/events.h). */
	if ((rule = lm_event_log_parse(bytes, size, &log, &at)) != NULL)
		return fail_at("the event log is refused at line ", decimal(at, number), rule);
	if ((log.events > 0 &&
	     (v->log = heap_alloc((size_t)log.events * sizeof v->log[0], sizeof(uint64_t))) == NULL) ||
	    (log.chaos_words > 0 &&
	     (words = heap_alloc((size_t)log.chaos_words * sizeof words[0], sizeof(uint32_t))) == NULL))
		return fail("out of memory for the event log", "");
	if ((rule = lm_event_log_run_events(&log, v->log, words, &at)) != NULL)
		return fail_at("the event log is refused at event (from 0) ", decimal(at, number), rule);
	v->log_count = (size_t)log.events;
	return true;
}

/* Returns the version line's address in the exported memory. */
const char *
lm_wasm_version(void)
{
	return lm_version();
}

int
lm_wasm_selftest(void)
{
	return lm_selftest();
}

/* A buffer of size bytes for the host to fill (the PROM image, the log); 0 when memory is out. */
void *
lm_wasm_alloc(size_t size)
{
	return heap_alloc(size, 16u);
}

/* The last refusal's text, NUL-terminated; empty when nothing was refused. */
const char *
lm_wasm_error(void)
{
	return error_text;
}

/*
 * Assembles the machine into v as lm boot does (tools/lm/micro_machine.c)
 * from the checked PROM words. False, with the reason set, on a refusal.
 */
static bool
assemble(wasm_machine_t *v, size_t prom_count, uint32_t disk_blocks, const uint8_t *log, size_t log_size,
         uint32_t overlay_blocks, uint64_t write_generation)
{
	size_t align = lm_cadr_fetch_align();
	size_t storage = (lm_cadr_fetch_size() + align - 1u) / align * align;
	size_t words = (size_t)MEMORY_FRAMES * FRAME_WORDS;
	void *fetch_storage = heap_alloc(storage, align);
	uint32_t *memory_words = heap_alloc(words * sizeof memory_words[0], 16u);
	lm_cadr_fetch_t *fetch;
	uint64_t image_max;

	if (fetch_storage == NULL || memory_words == NULL)
		return fail("out of memory for the machine", "");
	fetch = lm_cadr_fetch_init(fetch_storage, storage);
	if (fetch == NULL || !lm_cadr_memory_init(&v->memory, memory_words, words, MEMORY_FRAMES) ||
	    !lm_cadr_power_on(&v->m, fetch, &v->measure, prom_words, prom_count))
		return fail("power-on failed", "");
	if (!attach_disk(v, disk_blocks, overlay_blocks, write_generation))
		return false;
	/* The reference runs deterministic time and no audio (engine 9.1). */
	v->m.deterministic = true;
	if (!lm_cadr_iob_init(&v->iob, &v->m, &v->memory, &(lm_cadr_iob_host_t){.click = NULL}) ||
	    !lm_cadr_tv_init(&v->tv, &v->memory) ||
	    !lm_cadr_chaos_init(&v->chaos, &v->memory, &v->label, NULL,
	                        &(lm_cadr_chaos_host_t){.transmit = NULL}))
		return fail("the device models refuse to attach", "");
	v->bus = lm_cadr_memory_bus(&v->memory);
	v->core = (lm_state_core_t){.cpu = &v->m, .measure = &v->measure, .memory = &v->memory,
	                            .disk = &v->disk, .iob = &v->iob, .tv = &v->tv, .chaos = &v->chaos};
	/* An image records at most the overlay's blocks; the screen is the reference's height. */
	image_max = lm_state_image_max(MEMORY_FRAMES, overlay_blocks);
	v->screen_size = lm_cadr_tv_pbm_size(LM_CADR_TV_REFERENCE_HEIGHT);
	if (image_max > SIZE_MAX || (v->image = heap_alloc((size_t)image_max, 16u)) == NULL ||
	    (v->screen = heap_alloc(v->screen_size, 16u)) == NULL)
		return fail("out of memory for the state image and the screen", "");
	v->image_capacity = (size_t)image_max;
	return read_log(v, log, log_size);
}

/*
 * Powers the machine on: the PROM image at prom (the profile's, by size
 * and SHA-256), a base disk image of disk_blocks blocks served by
 * lm_host.disk_read, the event log at log (log_size 0 for none) replayed
 * from power-on, and a write overlay of overlay_blocks blocks, from 1 to
 * the disk's blocks, whose write generation starts at write_generation
 * (below 2^63). The host's buffers are read here only and may be reused
 * afterwards. False, with the reason in lm_error, on a refusal;
 * the instance then holds no machine, and a second call is refused
 * whatever the first's result.
 */
bool
lm_wasm_create(const uint8_t *prom, size_t prom_size, uint32_t disk_blocks, const uint8_t *log,
               size_t log_size, uint32_t overlay_blocks, uint64_t write_generation)
{
	size_t count;
	wasm_machine_t *v;

	if (created)
		return fail("a module instance holds one machine", "");
	created = true;
	if (!in_memory(prom, prom_size) || !in_memory(log, log_size))
		return fail("a buffer lies outside the memory", "");
	if (!lm_cadr_prom_read(prom, prom_size, prom_words, &count) || prom_size != sizeof prom_image)
		return fail("not the profile's PROM image (size or SHA-256)", "");
	for (size_t i = 0; i < prom_size; i++)
		prom_image[i] = prom[i];
	if ((v = heap_alloc(sizeof *v, 16u)) == NULL)
		return fail("out of memory for the machine", "");
	v->digest = LM_CADR_RECORD_DIGEST_INIT;
	if (!assemble(v, count, disk_blocks, log, log_size, overlay_blocks, write_generation)) {
		lm_disk_detach();
		return false;
	}
	vm = v;
	error_text[0] = '\0';
	return true;
}

/*
 * Runs the machine as lm boot does: until it has taken `steps` steps
 * (BUDGET), it stands at boundary `boundary` (BOUNDARY), or it stops. A
 * boundary is numbered by its record count, icount + 1, as the
 * reference's stop_at counts; `boundary` 0 runs to no boundary. The run
 * folds the record of every boundary it passes into the machine's record
 * digest (lm_cadr_run_to), which lm_digest gives. Returns the stop's
 * status (lm_cadr_status_t), whose cause and address lm_stop_cause and
 * lm_stop_upc give; -1 with no machine.
 */
int32_t
lm_wasm_run(uint64_t steps, uint64_t boundary)
{
	lm_cadr_run_t run;
	uint64_t left = steps;

	if (vm == NULL)
		return -1;
	run = (lm_cadr_run_t){.iob = &vm->iob, .tv = &vm->tv, .chaos = &vm->chaos, .log = vm->log,
	                      .log_count = vm->log_count, .peer = vm->peer};
	return (int32_t)lm_cadr_run_to(&vm->m, &vm->measure, &vm->bus, &run, boundary, &left, &vm->digest,
	                               &vm->stop);
}

/*
 * The record digest of the machine's runs since power-on (lm_cadr_run_to)
 * and the records it folds; 0 with no machine.
 */
uint64_t
lm_wasm_digest(void)
{
	return vm != NULL ? vm->digest.value : 0;
}

uint64_t
lm_wasm_digest_records(void)
{
	return vm != NULL ? vm->digest.records : 0;
}

/* The machine's counts (lm_cadr_counts_t) and the TV's mode register; 0 with no machine. */
uint64_t
lm_wasm_steps(void)
{
	return vm != NULL ? vm->m.counts.steps : 0;
}

uint64_t
lm_wasm_icount(void)
{
	return vm != NULL ? vm->m.counts.icount : 0;
}

uint64_t
lm_wasm_vtime(void)
{
	return vm != NULL ? vm->m.counts.vtime : 0;
}

uint64_t
lm_wasm_events_delivered(void)
{
	return vm != NULL ? vm->m.counts.events_delivered : 0;
}

/* The replayed log's events. */
uint64_t
lm_wasm_events_logged(void)
{
	return vm != NULL ? vm->log_count : 0;
}

uint32_t
lm_wasm_tv_mode(void)
{
	return vm != NULL ? vm->tv.state.mode : 0;
}

/* The last run's stop report (lm_cadr_stop_t); 0 with no machine. */
uint32_t
lm_wasm_stop_cause(void)
{
	return vm != NULL ? (uint32_t)vm->stop.cause : 0;
}

uint32_t
lm_wasm_stop_upc(void)
{
	return vm != NULL ? vm->stop.upc : 0;
}

uint64_t
lm_wasm_stop_word(void)
{
	return vm != NULL ? vm->stop.word : 0;
}

/*
 * The machine's identity for IDNT (lm_state_core_t identity), computed
 * once: the one lm_declare_base or a load set, else the whole base image
 * hashed as lm_host.disk_read serves it. False, with the reason set, when
 * it cannot be computed.
 */
static bool
identify(wasm_machine_t *v)
{
	if (v->identified)
		return true;
	if (!lm_state_identify(&v->base, &v->label, &v->core.identity))
		return fail("cannot hash the disk image, or its label's current band or microload names no partition", "");
	v->identified = true;
	return true;
}

/*
 * Saves the machine as a state image (lm_save_state) and returns its
 * address, lm_saved_size bytes long, valid until the next save. NULL,
 * with the reason in lm_error, when there is no machine or the save is
 * refused. With no base declared and no image loaded, the first save
 * computes the identity, reading the whole base image. With an overlay
 * set (lm_set_overlay) the image names it and its write generation and
 * records no blocks (docs/state-contract.md 3.7).
 */
const uint8_t *
lm_wasm_save_state(void)
{
	lm_state_rule_t rule;

	if (vm == NULL) {
		fail("no machine", "");
		return NULL;
	}
	vm->image_size = 0;
	if (!identify(vm))
		return NULL;
	if ((rule = lm_save_state(&vm->core, vm->image, vm->image_capacity, &vm->image_size)) !=
	    LM_STATE_OK) {
		vm->image_size = 0;
		fail("the state is not saved: ", lm_state_rule_name(rule));
		return NULL;
	}
	return vm->image;
}

size_t
lm_wasm_saved_size(void)
{
	return vm != NULL ? vm->image_size : 0;
}

/*
 * Declares the base disk image the host serves: sha256, LM_SHA256_BYTES
 * bytes, is the SHA-256 of the base before any persistent overlay is
 * applied, which a load compares with IDNT's and a save records there
 * (lm_state_identify_declared). For a host that serves the base with its
 * saved overlay applied, so the core cannot hash it; it reads the label's
 * current band and microload partitions to name them. False, with the
 * reason in lm_error, with no machine or when they cannot be read.
 */
bool
lm_wasm_declare_base(const uint8_t *sha256)
{
	if (vm == NULL)
		return fail("no machine", "");
	if (!in_memory(sha256, LM_SHA256_BYTES))
		return fail("a buffer lies outside the memory", "");
	if (!lm_state_identify_declared(&vm->base, &vm->label, sha256, &vm->core.identity))
		return fail("the disk's label names no current band or microload partition it holds", "");
	vm->identified = true;
	return true;
}

/*
 * Names the host's persistent overlay the disk's writes go to: id, the
 * LM_STATE_OVERLAY_BYTES bytes of its identifier, nonzero (state contract
 * 3.7). From then on a save records the identifier and the write
 * generation instead of the blocks, and a load accepts only an image of
 * that overlay at the disk's write generation. The host sets it after
 * loading an image that records its own blocks, which a load refuses
 * once it is set. False, with the reason in lm_error, with no machine or
 * a zero identifier.
 */
bool
lm_wasm_set_overlay(const uint8_t *id)
{
	bool zero = true;

	if (vm == NULL)
		return fail("no machine", "");
	if (!in_memory(id, LM_STATE_OVERLAY_BYTES))
		return fail("a buffer lies outside the memory", "");
	for (size_t i = 0; i < LM_STATE_OVERLAY_BYTES; i++)
		zero = zero && id[i] == 0;
	if (zero)
		return fail("the overlay identifier is zero, which names no overlay", "");
	for (size_t i = 0; i < LM_STATE_OVERLAY_BYTES; i++)
		vm->core.overlay_id[i] = id[i];
	return true;
}

/*
 * Loads the state image image[0, size) into the machine (lm_load_state;
 * docs/state-contract.md 5) with the PROM image lm_create checked and the
 * largest image the overlay allows as the bound of rule F2. Without a
 * declared base the identity is computed first, reading the whole base.
 * The machine keeps its time mode, and continues from the image's vtime.
 * Refused once the peer is attached, which comes after any load
 * (docs/chaosnet-peer.md 3.1). A refused image changes nothing. An
 * accepted one sets the log's
 * position to the image's events delivered, which a replayed log must
 * fit (lm_cadr_log_fits); one that does not leaves the instance with no
 * machine. The record digest restarts, folding the records from the load.
 * False, with the reason in lm_error, on any refusal.
 */
bool
lm_wasm_load_state(const uint8_t *image, size_t size)
{
	lm_state_rule_t rule;

	if (vm == NULL)
		return fail("no machine", "");
	if (vm->peer != NULL)
		return fail("an image is loaded before the peer is attached", "");
	if (!in_memory(image, size))
		return fail("a buffer lies outside the memory", "");
	if (!identify(vm))
		return false;
	rule = lm_load_state(&vm->core, image, size, vm->image_capacity, prom_image, sizeof prom_image, NULL, 0,
	                     NULL, 0);
	if (rule != LM_STATE_OK)
		return fail("the state image is refused: ", lm_state_rule_name(rule));
	vm->digest = LM_CADR_RECORD_DIGEST_INIT;
	vm->stop = (lm_cadr_stop_t){0};
	if (vm->log_count != 0 && !lm_cadr_log_fits(&vm->m, vm->log, vm->log_count)) {
		vm = NULL;
		return fail("the event log does not fit the state image, so the instance holds no machine", "");
	}
	error_text[0] = '\0';
	return true;
}

/*
 * The screen as a PBM of the reference's height (lm_cadr_tv_pbm), as lm
 * boot --screen writes it; lm_screen_size bytes long, valid until the
 * next call. NULL, with the reason in lm_error, with no machine or a
 * dump that does not fill the buffer.
 */
const char *
lm_wasm_screen(void)
{
	if (vm == NULL) {
		fail("no machine", "");
		return NULL;
	}
	if (lm_cadr_tv_pbm(&vm->tv.state, LM_CADR_TV_REFERENCE_HEIGHT, vm->screen, vm->screen_size) !=
	    vm->screen_size) {
		fail("the screen cannot be dumped", "");
		return NULL;
	}
	return vm->screen;
}

size_t
lm_wasm_screen_size(void)
{
	return vm != NULL ? vm->screen_size : 0;
}

/*
 * Interactive time (engine 9.2) for a machine with no event log that has
 * taken no step, as lm boot --interactive allows it: from then on the host
 * delivers its time and its input between slices (lm_advance_time,
 * lm_offer_key, lm_mouse). False, with the reason in lm_error, otherwise.
 */
bool
lm_wasm_set_interactive(void)
{
	if (vm == NULL)
		return fail("no machine", "");
	if (vm->log_count != 0 || vm->m.counts.steps != 0)
		return fail("interactive time is set from power-on, with no event log", "");
	vm->m.deterministic = false;
	return true;
}

/*
 * The host's time between slices under interactive time
 * (lm_cadr_advance_time): vtime, in microseconds, is the machine's
 * starting value plus the host's monotonic time since; the clock never
 * moves backwards, and a slow host gives fewer ticks, not a burst. False
 * with no machine or under deterministic time.
 */
bool
lm_wasm_advance_time(uint64_t vtime)
{
	lm_cadr_run_t run;

	if (vm == NULL)
		return false;
	run = (lm_cadr_run_t){.iob = &vm->iob, .tv = &vm->tv, .chaos = &vm->chaos};
	return lm_cadr_advance_time(&vm->m, &run, vtime);
}

/*
 * Offers one keyboard word between slices under interactive time
 * (lm_cadr_iob_offer_key; device contract 7.2): 0 when the keyboard took
 * it, 1 when it is busy and the word is to be offered again later, 2 when
 * the word is refused (wider than 24 bits, or its boot signal refused).
 * -1, with nothing changed, with no machine or under deterministic time,
 * whose keys come only from the log.
 */
int32_t
lm_wasm_offer_key(uint32_t word)
{
	_Static_assert(LM_CADR_IOB_KEY_TAKEN == 0 && LM_CADR_IOB_KEY_BUSY == 1 && LM_CADR_IOB_KEY_REFUSED == 2,
	               "the export's codes are the enum's");
	if (vm == NULL || vm->m.deterministic)
		return -1;
	return (int32_t)lm_cadr_iob_offer_key(&vm->iob, word);
}

/*
 * One mouse event between slices under interactive time
 * (lm_cadr_iob_mouse; device contract 7.3). False, with nothing changed,
 * with no machine, under deterministic time, or for a count or switch
 * outside the board's range.
 */
bool
lm_wasm_mouse(int32_t dx, int32_t dy, uint32_t switches)
{
	return vm != NULL && lm_cadr_iob_mouse(&vm->iob, dx, dy, switches);
}

/*
 * What the host reads to track an absolute pointer (LM_A_MEM_MOUSE_* in lm/address_layout.h):
 * seven words, refreshed at each call, of which [0] to [4] are the A-memory
 * words A-MOUSE-CURSOR-STATE, A-MOUSE-X, A-MOUSE-Y, A-MOUSE-LAST-H1 and
 * A-MOUSE-LAST-H2, raw, and [5] and [6] the words a bus read of 764104 and
 * 764106 would return now (lm_cadr_iob_mouse_words). It changes nothing in
 * the machine: no bus read, so CSR bit 4 stays. The host calls it between
 * slices only; NULL with no machine.
 */
const uint32_t *
lm_wasm_mouse_observe(void)
{
	enum { A_WORDS = 5 };
	static const uint32_t a_words[A_WORDS] = {LM_A_MEM_MOUSE_CURSOR_STATE, LM_A_MEM_MOUSE_X, LM_A_MEM_MOUSE_Y,
	                                          LM_A_MEM_MOUSE_LAST_H1, LM_A_MEM_MOUSE_LAST_H2};
	static uint32_t observed[A_WORDS + 2];
	/* The highest of the five; lm_cadr_a masks the index besides. */
	_Static_assert(LM_A_MEM_MOUSE_LAST_H2 < LM_CADR_A_MEMORY_WORDS, "the mouse words lie in A memory");

	if (vm == NULL)
		return NULL;
	for (size_t i = 0; i < A_WORDS; i++)
		observed[i] = *lm_cadr_a(&vm->m, a_words[i]);
	lm_cadr_iob_mouse_words(&vm->iob, &observed[A_WORDS]);
	return observed;
}

/*
 * The micro-PC of the next step, with bit 14 set while the PROM is the
 * fetch source (lm_observe_micro_pc; docs/inside-view.md 3.2); -1 with no
 * machine. Changes nothing.
 */
int32_t
lm_wasm_micro_pc(void)
{
	if (vm == NULL)
		return -1;
	return (int32_t)lm_observe_micro_pc(&vm->m);
}

/*
 * Fills [out, out + capacity) with the snapshot of the parts asked for
 * (lm_observe; docs/inside-view.md 3.3) and returns the record's length;
 * 0, with lm_error set, with no machine, for a buffer outside the memory
 * or one too small for the record's head. `selected` is the address of
 * the FEF the Listing part disassembles. Changes nothing in the machine.
 */
uint32_t
lm_wasm_observe(uint32_t parts, uint32_t selected, uint8_t *out, uint32_t capacity)
{
	if (vm == NULL) {
		fail("lm_observe: ", "no machine");
		return 0;
	}
	if (out == NULL || !in_memory(out, capacity)) {
		fail("lm_observe: ", "a buffer lies outside the memory");
		return 0;
	}
	if (capacity < LM_OBSERVE_HEAD_BYTES) {
		fail("lm_observe: ", "a buffer too small for the snapshot's head");
		return 0;
	}
	return (uint32_t)lm_observe(&vm->m, &vm->memory.physical, parts, selected, out, capacity);
}

/*
 * The TV memory (lm_cadr_tvds_t memory), lm_framebuffer_words words: pixel
 * i in display order is bit i mod 32 of word i / 32 (lm_cadr_tv_pbm), 768
 * pixels a line. The host reads it between slices only; NULL and 0 with
 * no machine.
 */
const uint32_t *
lm_wasm_framebuffer(void)
{
	return vm != NULL ? vm->tv.state.memory : NULL;
}

uint32_t
lm_wasm_framebuffer_words(void)
{
	return vm != NULL ? LM_CADR_TV_MEMORY_WORDS : 0;
}

/*
 * The disk for the host's write-behind (design.md 10.2), read between
 * slices: the write generation, the next block written since its mark
 * was last taken (lm_disk_take_dirty; the disk's blocks when none, 0 with
 * no machine), and a block's overlay copy, its LM_DISK_BLOCK_BYTES bytes
 * valid until the next slice (0 when the block has none: its content is
 * the base's).
 */
uint64_t
lm_wasm_disk_write_generation(void)
{
	return lm_disk_write_generation();
}

uint32_t
lm_wasm_disk_take_dirty(uint32_t from)
{
	return lm_disk_take_dirty(from);
}

const uint8_t *
lm_wasm_disk_overlay_block(uint32_t block)
{
	return lm_disk_find_overlay(block);
}

/* --- The Chaosnet peer and the lazy pack (docs/chaosnet-peer.md 3.1, 6.5, 7) --- */

/* The interface's transmit service: each packet the guest sends goes to the peer, stamped with vtime. */
static void
transmit_to_peer(void *context, const uint32_t *words, uint32_t count)
{
	wasm_machine_t *v = context;

	/* A full queue drops the packet, as a busy network does; the guest retransmits. */
	(void)lm_peer_receive(v->peer, words, count, v->m.counts.vtime);
}

/* The interactive peer's time of day: the host's, in seconds since 1900. */
static uint64_t
host_time_of_day(void *context)
{
	int64_t seconds = lm_host_time_of_day();

	(void)context;
	return (seconds < 0 ? 0u : (uint64_t)seconds) + LM_PEER_SECONDS_1900_TO_1970;
}

/* The download sink's callbacks: each passes the peer's call to the host's import of the same name. */
static void *
sink_begin(const lm_sink_t *sink, const char *name, uint32_t name_len, lm_sink_mode_t mode)
{
	(void)sink;
	return (void *)(uintptr_t)lm_host_download_begin(name, name_len, (uint32_t)mode);
}

static bool
sink_append(const lm_sink_t *sink, void *file, const uint8_t *bytes, uint32_t count)
{
	(void)sink;
	return lm_host_download_append((uint32_t)(uintptr_t)file, bytes, count) != 0;
}

/* The browser saves a file with the time the user answers, so the peer's time is not passed on. */
static void
sink_finish(const lm_sink_t *sink, void *file, uint64_t time)
{
	(void)sink;
	(void)time;
	lm_host_download_finish((uint32_t)(uintptr_t)file);
}

static void
sink_discard(const lm_sink_t *sink, void *file)
{
	(void)sink;
	lm_host_download_discard((uint32_t)(uintptr_t)file);
}

static const lm_sink_t browser_sink = {
	.begin = sink_begin, .append = sink_append, .finish = sink_finish, .discard = sink_discard};

/*
 * Attaches the Chaosnet peer at MIT-OZ, serving the release pack at
 * the root from a lazy store (lm_pack_open_index): the index_size bytes at
 * index are the pack's index, which the host has checked against the
 * manifest's SHA-256, and file_size is the whole pack's size. The core
 * copies the index and allocates the data area, in which the host stages
 * each fetch (lm_pack_next_fetch). The peer answers TIME with the host's
 * time of day (lm_host.time_of_day), so it needs interactive time; it
 * attaches after any load (lm_load_state is refused from then on) and
 * takes its addresses and zone from the site whose host is at the
 * interface's address (lm_peer_site_config). It also serves an empty
 * upload store at /upload/ (lm_upload) and writes /download/ to the
 * host's sink (lm_host.download_*). One attempt per machine
 * past the arguments' checks, whatever its result, since nothing
 * allocated is freed. False, with the
 * reason in lm_error, on a refusal: the machine then runs without a peer.
 */
bool
lm_wasm_peer_attach(const uint8_t *index, size_t index_size, uint32_t file_size)
{
	lm_peer_config_t config = {.time_mode = LM_PEER_TIME_INTERACTIVE,
	                           .time_of_day = host_time_of_day,
	                           .sink = &browser_sink,
	                           .limits = LM_PEER_DOWNLOAD_LIMITS};
	lm_pack_error_t refused;
	lm_pack_t *pack;
	lm_peer_t *peer;
	lm_upload_t *uploads;
	uint8_t *copy, *buffer;
	uint32_t bad;
	char number[21], address[7];

	if (vm == NULL)
		return fail("no machine", "");
	if (vm->peer_tried)
		return fail("a machine attaches its peer once", "");
	/* The interface's address, which a loaded image may have restored, selects the site. */
	if (lm_peer_site_config(&config, vm->chaos.state.host_address) == NULL)
		return fail("no site has the interface's address ", octal16(vm->chaos.state.host_address, address));
	if (vm->m.deterministic)
		return fail("the browser's peer fetches the pack lazily, which needs interactive time", "");
	if (!in_memory(index, index_size))
		return fail("a buffer lies outside the memory", "");
	if (index_size == 0 || index_size > file_size || file_size > LM_PACK_SIZE_MAX)
		return fail("the pack's index or size is out of range", "");
	/* From here what is allocated is never freed, so a refusal ends the attempts. */
	vm->peer_tried = true;
	copy = heap_alloc(index_size, 16u);
	buffer = heap_alloc(file_size - index_size, 16u);
	pack = heap_alloc(sizeof *pack, 16u);
	peer = heap_alloc(sizeof *peer, 16u);
	uploads = heap_alloc(sizeof *uploads, 16u);
	vm->fetches = heap_alloc(LM_STORE_ENTRIES_MAX * sizeof vm->fetches[0], 16u);
	if (copy == NULL || buffer == NULL || pack == NULL || peer == NULL || uploads == NULL || vm->fetches == NULL)
		return fail("out of memory for the pack", "");
	__builtin_memcpy(copy, index, index_size);
	if ((refused = lm_pack_open_index(copy, index_size, file_size, buffer, file_size - index_size, pack,
	                                  &bad)) != LM_PACK_OK) {
		if (bad == LM_PACK_NO_ENTRY)
			return fail("the pack's index is refused: ", lm_pack_strerror(refused));
		return fail_at("the pack's index is refused at entry ", decimal(bad, number),
		               lm_pack_strerror(refused));
	}
	lm_upload_open(uploads);
	if (!lm_peer_init(peer, &config) || !lm_peer_mount(peer, LM_PEER_MOUNT_ROOT, &pack->store) ||
	    !lm_peer_mount(peer, LM_PEER_MOUNT_UPLOAD, &uploads->store))
		return fail("the peer refuses its configuration", "");
	vm->pack = pack;
	vm->peer = peer;
	vm->uploads = uploads;
	vm->chaos.host = (lm_cadr_chaos_host_t){.transmit = transmit_to_peer, .context = vm};
	error_text[0] = '\0';
	return true;
}

/*
 * The host's next fetch, between slices (lm_pack_wanted): five words, the
 * first and last entry, the byte range of the pack file (offset and
 * length) and the address in the memory where the host stages the
 * range's bytes before lm_pack_fetched. Every entry of it is fetching
 * until the host reports the fetch, exactly once, with lm_pack_fetched or
 * lm_pack_fetch_failed. NULL with no peer or no entry wanted. The words
 * are valid until the next call.
 */
const uint32_t *
lm_wasm_pack_next_fetch(void)
{
	lm_pack_fetch_t f;

	if (vm == NULL || vm->pack == NULL || !lm_pack_wanted(vm->pack, &f))
		return NULL;
	vm->fetches[f.first] = f;
	vm->fetch_out[0] = f.first;
	vm->fetch_out[1] = f.last;
	vm->fetch_out[2] = f.offset;
	vm->fetch_out[3] = f.length;
	/* lm_pack_wanted keeps the range inside the data area, which follows the index in the file. */
	vm->fetch_out[4] = (uint32_t)(uintptr_t)(vm->pack->buffer + (f.offset - vm->pack->index_size));
	return vm->fetch_out;
}

/* Whether first heads a fetch lm_pack_next_fetch handed out and the host has not reported. */
static bool
fetch_outstanding(uint32_t first)
{
	const lm_pack_t *pack = vm != NULL ? vm->pack : NULL;

	return pack != NULL && first < pack->store.count && pack->state[first] == LM_PACK_FETCHING &&
	       pack->owner[first] == first && pack->fetch_last[first] == vm->fetches[first].last;
}

/*
 * The host has staged the bytes of the fetch headed by entry first at
 * the address lm_pack_next_fetch gave: each entry still in the fetch is
 * copied and verified (lm_pack_supply), becoming present, or failed on a
 * mismatch. Returns the number of entries that failed verification, or
 * -1, changing nothing, when first heads no outstanding fetch.
 */
int32_t
lm_wasm_pack_fetched(uint32_t first)
{
	lm_pack_t *pack;
	lm_pack_fetch_t f;
	uint32_t at;
	int32_t failed = 0;

	if (!fetch_outstanding(first))
		return -1;
	pack = vm->pack;
	f = vm->fetches[first];
	/* Pack order makes the fetch's entries' data contiguous (section 6.2). */
	at = f.offset - pack->index_size;
	for (uint32_t i = f.first; i <= f.last; i++) {
		uint32_t length = pack->store.entry(&pack->store, i).length;

		if (pack->state[i] == LM_PACK_FETCHING && pack->owner[i] == f.first) {
			(void)lm_pack_supply(pack, i, pack->buffer + at, length);
			failed += pack->state[i] == LM_PACK_FAILED ? 1 : 0;
		}
		at += length;
	}
	return failed;
}

/*
 * The host could not fetch the fetch headed by entry first
 * (lm_pack_fetch_failed): that entry fails, so the read waiting on it
 * fails, and the rest become absent. False, changing nothing, when first
 * heads no outstanding fetch.
 */
bool
lm_wasm_pack_fetch_failed(uint32_t first)
{
	return fetch_outstanding(first) && lm_pack_fetch_failed(vm->pack, &vm->fetches[first]);
}

/* --- Uploads (docs/chaosnet-peer.md 6.3) --- */

/*
 * The first of an upload's two steps, between slices: checks the user's
 * file, named by the name_len bytes at name (its own last name component
 * as the browser gave it), of length bytes and modified now
 * (lm_host.time_of_day), against every rule of section 6.3
 * (lm_upload_check), and only then allocates its length bytes for the
 * host to fill: the buffer's address, which lm_upload_add then adds. A
 * refused file allocates nothing, so the memory uploads take, which is
 * never freed, is the store's at most. NULL, with the reason in lm_error,
 * with no peer attached, a range outside the memory, a refusal, or no
 * memory; a reservation not yet added is dropped (its buffer stays
 * allocated and unused, as a host that does not add it chose).
 */
uint8_t *
lm_wasm_upload_reserve(const char *name, size_t name_len, size_t length)
{
	lm_upload_error_t refused;
	int64_t seconds;
	uint64_t mtime;

	if (vm == NULL || vm->uploads == NULL)
		return fail("uploads need the Chaosnet peer, which is not attached", ""), NULL;
	vm->reserved.bytes = NULL;
	vm->reserved.length = 0;
	if (!in_memory(name, name_len))
		return fail("a buffer lies outside the memory", ""), NULL;
	seconds = lm_host_time_of_day();
	mtime = seconds < 0 ? 0u : (uint64_t)seconds;
	if ((refused = lm_upload_check(vm->uploads, name, name_len, length, mtime)) != LM_UPLOAD_OK)
		return fail("the upload is refused: ", lm_upload_strerror(refused)), NULL;
	if ((vm->reserved.bytes = heap_alloc(length, 16u)) == NULL)
		return fail("out of memory for the upload", ""), NULL;
	/* lm_upload_check bounded name_len by the name rules. */
	__builtin_memcpy(vm->reserved.name, name, name_len);
	vm->reserved.name_len = name_len;
	vm->reserved.length = length;
	vm->reserved.mtime = mtime;
	error_text[0] = '\0';
	return vm->reserved.bytes;
}

/*
 * The second step: adds the file lm_upload_reserve reserved, whose bytes
 * the host has written to the buffer it returned and never writes again;
 * the store serves them for the machine's life. False, with the reason in
 * lm_error, when nothing is reserved.
 */
bool
lm_wasm_upload_add(void)
{
	lm_upload_error_t refused;

	if (vm == NULL || vm->reserved.bytes == NULL)
		return fail("no upload is reserved", "");
	refused = lm_upload_add(vm->uploads, vm->reserved.name, vm->reserved.name_len, vm->reserved.bytes,
	                        vm->reserved.length, vm->reserved.mtime);
	vm->reserved.bytes = NULL;
	vm->reserved.length = 0;
	/* Nothing changed the store since the reservation's check, so this holds; checked all the same. */
	if (refused != LM_UPLOAD_OK)
		return fail("the upload is refused: ", lm_upload_strerror(refused));
	error_text[0] = '\0';
	return true;
}

/* T1: the compiled microload (docs/design-ucode-compiler.md 3.2, 3.3, 7) */

static const uint8_t t1_abi[LM_T1_ABI_VERSION_BYTES] = LM_T1_ABI_VERSION;
static uint8_t t1_state_digest[LM_SHA256_BYTES];

_Static_assert(LM_T1_SLOT_COUNT == LM_CADR_CONTROL_STORE_WORDS && (LM_T1_SLOT_COUNT & (LM_T1_SLOT_COUNT - 1u)) == 0,
               "T1 ABI: one slot for each control-store address, masked by the count less one");

/* A block's C type, LM_T1_TYPE_BLOCK: the working values' address in, a status out. */
typedef uint32_t t1_block_t(struct lm_cadr_step *working);

/*
 * The entry the fetch source is offered (3.2): calls the module's table
 * slot of the control-store address. In Wasm32 a function pointer is a
 * table index, so the call is a call_indirect of the block type. The
 * caller's quiet test has checked that the address is below 16,384; the
 * mask keeps the index inside the block region whatever it is given.
 */
static uint32_t
t1_enter(struct lm_cadr_step *working, uint32_t address)
{
	t1_block_t *block = (t1_block_t *)(uintptr_t)(LM_T1_SLOT_BASE + (address & (LM_T1_SLOT_COUNT - 1u)));

	return block(working);
}

/* The code ABI version this core was built with, LM_T1_ABI_VERSION_BYTES bytes (section 7 step 3). */
const uint8_t *
lm_wasm_t1_abi(void)
{
	return t1_abi;
}

/*
 * The claim (section 7 step 4) of the control-store digest at digest, 32
 * bytes: granted once in the life of the instance, before the module is
 * instantiated. False, with the reason in lm_error, with no machine, a
 * buffer outside the memory, or a claim already granted.
 */
bool
lm_wasm_t1_claim(const uint8_t *digest)
{
	if (vm == NULL)
		return fail("no machine", "");
	if (!in_memory(digest, LM_SHA256_BYTES))
		return fail("a buffer lies outside the memory", "");
	if (!lm_cadr_fetch_claim(vm->m.fetch, digest))
		return fail("a module was already claimed in this instance", "");
	error_text[0] = '\0';
	return true;
}

/*
 * The offer (section 7 step 6), after the claimed module's instantiation
 * has written the block region: from now on the fetch source answers with
 * the module whenever its digest is the control store's. False, with the
 * reason in lm_error, with no machine or no claim granted.
 */
bool
lm_wasm_t1_offer(void)
{
	if (vm == NULL)
		return fail("no machine", "");
	if (!lm_cadr_fetch_offer(vm->m.fetch, t1_enter))
		return fail("no module is claimed", "");
	error_text[0] = '\0';
	return true;
}

/*
 * One step or one block (design 11): lm_run's run with run->one, and a
 * budget that covers a lookup's digest units and a block, so a block is
 * entered wherever the machine may enter one. Returns the stop's status;
 * -1 with no machine. Boundaries are crossed with their work made; their
 * records are not folded into lm_digest.
 */
int32_t
lm_wasm_t1_retire(void)
{
	lm_cadr_run_t run;

	if (vm == NULL)
		return -1;
	run = (lm_cadr_run_t){.iob = &vm->iob, .tv = &vm->tv, .chaos = &vm->chaos, .log = vm->log,
	                      .log_count = vm->log_count, .peer = vm->peer, .one = true};
	return (int32_t)lm_cadr_run(&vm->m, &vm->measure, &vm->bus, &run,
	                            LM_CADR_DIGEST_UNITS + LM_T1_BLOCK_STEPS + 1u, &vm->stop);
}

/*
 * The SHA-256 of the state image of the machine as it stands, stopped or
 * not (lm_state_digest), 32 bytes valid until the next call; NULL, with
 * the reason in lm_error, with no machine or when the image cannot be
 * written. The image is written to the save buffer, so the last image
 * lm_save_state returned is gone and lm_saved_size reads 0.
 */
const uint8_t *
lm_wasm_t1_state_digest(void)
{
	lm_state_rule_t rule;

	if (vm == NULL) {
		fail("no machine", "");
		return NULL;
	}
	vm->image_size = 0;
	if (!identify(vm))
		return NULL;
	if ((rule = lm_state_digest(&vm->core, vm->image, vm->image_capacity, t1_state_digest)) != LM_STATE_OK) {
		fail("the state is not written: ", lm_state_rule_name(rule));
		return NULL;
	}
	return t1_state_digest;
}

/* The steps retired in T1's blocks since power-on or a load (lm_cadr_measure_t); 0 with no machine. */
uint64_t
lm_wasm_t1_compiled_steps(void)
{
	return vm != NULL ? vm->measure.compiled_steps : 0;
}
