# Band format (System 100.0, microcode 323)

A band is a LOD partition holding a saved virtual memory (design.md
section 10.1). This contract states how its blocks map to virtual pages,
so that a loader can rebuild the virtual memory image from the partition
alone. The numbers are in the `band` section of `profiles/100/disk.json`,
each with its citation; this document names them by their keys and cites
the release for the rules that are not single values. `tools/band-decode`
and `LM::Band` (`tools/lib/lm/band.rb`) implement it, and
`profiles/100/evidence/E11.md` part 2 records the release disk decoded
with it. Paths are inside `sys-100-0.tar.gz`; numbers are decimal unless
marked octal.

## Words, blocks and pages

A block is `block.words` (256) words; each word is four bytes, least
significant first (E11 part 1). One band block holds one virtual page of
the same size. A virtual address's page is its `page_field` (bits 8-23:
VMA-PAGE-ADDR-PART), its word within the page the bits below. Pointers
in the band's tables are read through `pointer_field` (%%Q-POINTER, bits
0-24); a page number is never wider than `page_field`, so a band holds at
most 65,536 pages.

## Header

Block `header_block.block` (1) of every band is virtual page 1, the
system-communication area, at address `system_communication_address`
(256, octal 400). Its words are indexed by SYSTEM-COMMUNICATION-AREA-QS;
`words` lists those the disk tools read. A saved band's header carries:

| Word | Name | Content in a saved band |
|---|---|---|
| 0 | %SYS-COM-AREA-ORIGIN-PNTR | address of the REGION-ORIGIN table (`origin_pointer`) |
| 1 | %SYS-COM-VALID-SIZE | blocks of the band in use, times 256, with no data type (sys/ucadr/uc-cold-disk.lisp:216-218) |
| 8 | %SYS-COM-BAND-FORMAT | the format, a plain integer (uc-cold-disk.lisp:130-136) |
| 24 | %SYS-COM-DESIRED-MICROCODE-VERSION | microcode version, low halfword |
| 25 | %SYS-COM-HIGHEST-VIRTUAL-ADDRESS | the page after the end of the highest non-free region, times 256 (sys/sys/qmisc.lisp:1882-1886, 1924-1935) |

The valid size and highest address are read as page numbers: the word
masked by `page_number.mask`, shifted right by `page_number.shift`.

## Formats

The restore compares the whole format word against `layouts`
(uc-cold-disk.lisp:337-340); DESCRIBE-PARTITION compares only its low
halfword against `formats` (sys/io/disk.lisp:1124-1127). The two agree
on every band of the release disk.

| Value | Layout | Restore routine |
|---|---|---|
| 512 (octal 1000) | regionwise ("compressed") | DISK-RESTORE-REGIONWISE |
| 513 (octal 1001) | incremental | DISK-RESTORE-INCREMENTAL |
| any other | page image | uc-cold-disk.lisp:341-350 |

There are no run codes, page headers, zero-page elision or end marker in
any format. Compression consists of storing only the pages each region
uses, region after region; the band's region tables say where each run
belongs.

### Page image (format 0)

Block v holds virtual page v, for v below the smaller of the valid size
and the partition size (uc-cold-disk.lisp:342-349). Pages past the valid
size are not part of the band. The release's cold band `LOD1` is a page
image.

### Regionwise (format 512)

1. Blocks 0 to `low_pages` - 1 (0-2) hold virtual pages 0-2
   (uc-cold-disk.lisp:331-336, 352-358).
2. The region tables. `areas` gives the region number of each table: a
   fixed area's region number is its position in AREA-LIST
   (sys/cold/qcom.lisp:221-277; GET-AREA-ORIGINS,
   sys/ucadr/uc-storage-allocation.lisp:858-868). Header word 0 holds the
   REGION-ORIGIN table's address T. Entry r of REGION-ORIGIN, at address
   T + r, holds the origin of region r; entry 4 (REGION-ORIGIN's own
   region) equals T. The REGION-LENGTH, REGION-BITS and
   REGION-FREE-POINTER tables start at the origins in entries 5, 6 and 7,
   and the number of regions is origin(REGION-LENGTH) - T: the tables
   are laid end to end (uc-cold-disk.lisp:412-415).
3. The restore reads the tables before it knows where they are in the
   band: it reads virtual pages `table_window.first_page` (7) to
   `table_window.end_page` - 1 (15) from blocks 3 onward, page v from
   block v - 4 (uc-cold-disk.lisp:373-383). The tables must lie in those
   pages.
4. From region `first_region` (3) up to the number of regions, a region
   whose REGION-BITS `space_type` field equals `space_type.free` (0) is
   skipped. Every other region r contributes
   P = page_field((free pointer + `page_round`) mod 2^32) pages, its free
   pointer rounded up to whole pages; they are virtual pages
   page_field(origin) to page_field(origin) + P - 1, held by the next P
   blocks in order (DISK-RR-1, uc-cold-disk.lisp:391-416). The region's
   pages from P up to its length are not in the band.
5. The valid size is the number of blocks the walk consumed, counting the
   low pages (uc-cold-disk.lisp:216-218). It is always below the
   partition size: the restore stops when the walk reaches the band's last
   block, after any region (uc-cold-disk.lisp:404, 410), and the save
   refuses a band that would (uc-cold-disk.lisp:205-206).
6. A loader also refuses a band whose low pages or table window lie
   past its end, whose REGION-ORIGIN entry 4 is not T, or whose walk
   places a page of the region tables on another block than the one
   step 3 read it from: the restore would run with tables that the
   decoded memory does not hold.

Regions 0-2 are one page each at virtual pages 0-2, so the walk from
region 0 gives the same placement as steps 1 and 4; DISK-SAVE writes
that way (uc-cold-disk.lisp:141-144, 189-224), and COMPARE-MEMORY-WITH-
PARTITION reads a band the same way (sys/io1/inc.lisp:172-217). Region 3
is MICRO-CODE-SYMBOL-AREA (`areas`, role `microcode`), virtual pages 3-6:
its free pointer is 0, so it takes no blocks; the microcode loader fills
those pages from the microcode partition, not the band
(uc-cold-disk.lisp:356-358, 563-566; qcom.lisp:225-227). The release's
`LOD2` is regionwise.

### Incremental (format 513)

An incremental band holds only the pages that differ from a regionwise
base band (uc-cold-disk.lisp:475-561; sys/io1/inc.lisp:49-97):

* Blocks 0-2: virtual pages 0-2 of the incremental world.
* Block `incremental.base_data_block` (3): word 0 is the base band's
  partition name, four characters as in a label; word
  `incremental.bitmap_size_word` (8) is the bitmap's length in bits.
* Block `incremental.base_free_pointers_block` (4): a copy of the first
  page of the base band's REGION-FREE-POINTER table. The restore refuses
  the band unless it equals the base band's (uc-cold-disk.lisp:519-537).
* Blocks from `incremental.bitmap_block` (5): the bitmap, B =
  ceil(length / 8192) blocks. Bit p is bit (p mod 32) of word floor(p /
  32), least significant bit first; 1 means virtual page p is not saved
  (unchanged from the base band).
* From block 5 + B: the regionwise walk from region `first_region`,
  except that only pages whose bit is 0 take a block. A bitmap length of
  0 means no bitmap: every page takes a block (uc-cold-disk.lisp:428).
* The restore reads the region tables as in a regionwise band, but from
  the nine blocks after the bitmap: they must hold virtual pages 7-15
  (uc-cold-disk.lisp:373-381, 555-559). Nothing in the save forces those
  pages to differ from the base band, so this holds only when they do.

The base band must be regionwise (uc-cold-disk.lisp:514). The restore
loads the base band first, then the incremental band over it.
Unverified (E11): the release disk has no incremental band, so no part of
this layout has been checked against data; the bitmap's bit order within
a word and the handling of pages past the bitmap's length are read from
the restore alone (DISK-RESTORE-BITMAP-SEARCH, uc-cold-disk.lisp:454-473,
reads past the bitmap without a bound). A loader that meets a page past
the bitmap's length refuses the band.

## What the band carries

The band carries the virtual pages of every non-free region up to its
free pointer, and pages 0-2. It does not carry the microcode area (pages
3-6), the page hash table or physical page data (both have free pointer
0 in `LOD2`; the boot rebuilds them), nor any region's pages past its
free pointer. %SYS-COM-HIGHEST-VIRTUAL-ADDRESS is the end of the highest
region; in `LOD2` it equals the largest origin plus length over the
non-free regions (E11 part 2).

## Boot path

DISK-RESTORE and COLD-SWAP-IN (uc-cold-disk.lisp:300-599) load a band:

1. Size physical memory in 16K-word steps, then read the label and find
   the band (the label's current band when none is named) and the PAGE
   partition (uc-cold-disk.lisp:314-331).
2. Read band blocks 0-2 into physical pages 0-2 and dispatch on the
   format word.
3. Expand the band into the PAGE partition: virtual page v goes to PAGE
   block v. A page image is copied whole; a regionwise band is walked as
   above. The restore stops (ILLOP) when a region runs past the band or
   past the PAGE partition (uc-cold-disk.lisp:404-410).
4. Read virtual pages 7 to W - 1 from PAGE into the same physical pages,
   W the wired size (%SYS-COM-WIRED-SIZE, word 15, in words), so
   physical page p holds virtual page p below W; store the memory size in
   %SYS-COM-MEMORY-SIZE (word 14); set the fixed area origins from the
   REGION-ORIGIN table; size the page hash table at four words per
   physical page, rounded up to a page and at most the space between
   PAGE-TABLE-AREA and PHYSICAL-PAGE-DATA (uc-cold-disk.lisp:567-599).
   What follows, up to the first macroinstruction, is the boot contract
   (E6).

Provisional (E6): a loader that fills memory directly from the band
gives the pages a band does not carry (past a free pointer, and any page
of no region) zero contents. Pages 3-6, the microcode area, are not
among them: their contents come from the microcode partition and are
the boot contract's to define (E6). The restore leaves whatever the PAGE
partition held; whether the guest ever reads such a page is what E6
settles. If it cannot be settled, zero stays.
