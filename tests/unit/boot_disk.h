/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * A small synthetic disk that lm_boot (docs/boot-contract.md) boots: a
 * label, a microload and a regionwise band whose fixed areas lie where
 * layout.json places them, and a PAGE partition. boot_disk_build() fills
 * boot_disk; a test may then change words with the setters before it
 * boots boot_disk_base. Numbers octal where the contract writes them so.
 */

#ifndef LM_TEST_BOOT_DISK_H
#define LM_TEST_BOOT_DISK_H

#include <stdint.h>

#include "lm/address_layout.h"
#include "lm/disk.h"
#include "lm/disk_layout.h"
#include "lm/word_table.h"

#define DISK_BLOCKS 1300u
#define PACK_BLOCKS 263245u   /* Trident T-300: 815 x 19 x 17 */
#define MCR_START 10u
#define MCR_SIZE 20u
#define BAND_START 40u
#define BAND_SIZE 16u
#define PAGE_START 100u
#define PAGE_SIZE_BLOCKS 1200u
#define ML_MAIN_BLOCK 12u     /* the main-memory section's first block */
#define ML_AM_DATA 20u        /* the A/M data's first word */
#define WIRED 172u            /* REGION-GC-POINTER's page */
#define DYNAMIC_PAGE (LM_DYNAMIC_ORIGIN / LM_PAGE_SIZE)
#define INIT_LIST_PAGE (LM_AREA_ORIGIN_INIT_LIST_AREA / LM_PAGE_SIZE)
#define ASM_PAGE (LM_AREA_ORIGIN_ADDRESS_SPACE_MAP / LM_PAGE_SIZE)
#define BAND_BLOCKS 11u       /* low 3, tables 4, ASM 1, INIT-LIST 1, dyn 2 */
#define HIGHEST_PAGE (DYNAMIC_PAGE + 4u)
#define REGIONS 256u
#define FIXED_TYPE 10u
#define NEW_TYPE 2u
#define FIX(n) (UINT32_C(01200000000) + (n))
#define NIL UINT32_C(0600000000)
#define TRUE_WORD UINT32_C(0600000005)
/* Region bits 14-23 but the representation: map status 3 at 20-22, meta
 * bits 19 and 18 set (neither oldspace nor extra PDL), as a world has. */
#define META_BITS (UINT32_C(01360) << 14)
#define STRUCTURE_BITS (LM_REGION_REPRESENTATION_TYPE_STRUCTURE << \
    LM_REGION_REPRESENTATION_TYPE_POS)

/*
 * Phase 5's world (B12-B16). The dynamic region, area and region 32,
 * holds the FEF in its first page (band block 9) and the free pointer in
 * its second (band block 10); the function cell and the stack group lie
 * in its third and fourth, past the free pointer, so PAGE's base blocks
 * hold them, as they hold AREA-REGION-LIST's page and the PDL arrays'.
 */
#define DYN LM_DYNAMIC_ORIGIN
#define CONS_AREA 32u
#define CONS_FREE 300u                    /* region 32's free pointer */
#define FEF_ADDR (DYN + 0100u)
#define FEF_PC 040u
#define FCELL (DYN + 2u * 256u + 040u)
#define SG_ADDR (DYN + 3u * 256u + 0100u)
#define RPDL_HEADER 0634003u              /* long: origin + 2 */
#define RPDL_LENGTH 2000u
#define RPDL_LIMIT 1500u
#define SPDL_HEADER 0674003u              /* short: origin + 1 */
#define SPDL_LENGTH 600u
#define SPDL_LIMIT 2000u
/* %DISK-RUN-LIGHT: a word of TV memory, at the start of the X-bus I/O space. */
#define RUN_LIGHT (UINT32_C(16515072) + 0100u)

/* The fixed areas of layout.json: origin and size in words. */
typedef struct boot_disk_area {
	uint32_t origin, words;
} boot_disk_area_t;

extern const boot_disk_area_t boot_disk_areas[LM_FIXED_AREA_COUNT];

/* The disk's blocks, and a base image (lm/disk.h) that reads them. */
extern uint8_t boot_disk[DISK_BLOCKS][LM_DISK_BLOCK_BYTES];
extern const lm_disk_t boot_disk_base;

/* Fills boot_disk with the bootable disk. */
void boot_disk_build(void);

/* Word w of a disk block, little-endian. */
void boot_disk_put(uint32_t block, uint32_t w, uint32_t v);
uint32_t boot_disk_get(const uint8_t *block, uint32_t w);

/* Label word w: word w % 256 of label block 0, 2 or 4 (disk.json). */
void boot_disk_label_word(uint32_t w, uint32_t v);

/* Four characters as a label word. */
uint32_t boot_disk_chars(const char *s);

/* Partition entry i of the label. */
void boot_disk_partition(uint32_t i, const char *name, uint32_t start,
    uint32_t size);

/* The A/M image's word i as boot_disk_build() writes it. */
uint32_t boot_disk_am_value(uint32_t i);

/* Word w of the microload partition. */
void boot_disk_ml(uint32_t w, uint32_t v);

/* Region r's entries in the band's region tables. */
void boot_disk_region(uint32_t r, uint32_t origin, uint32_t length,
    uint32_t type, uint32_t free_pointer);

/* Word va of PAGE's base block for its page. */
void boot_disk_put_page(uint32_t va, uint32_t v);

#endif
