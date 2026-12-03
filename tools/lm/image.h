/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_IMAGE_H
#define LM_TOOL_IMAGE_H

#include "lm/disk.h"

/*
 * Opens `path`, a raw disk image, as `disk`: a regular file of whole
 * blocks no larger than the largest pack type, read with pread on `*fd`.
 * Prints the image's size on stdout and returns 0, or prints a message
 * naming `tool` on stderr and returns -1. The caller closes `*fd` when it
 * is not negative.
 */
int lm_image_open(const char *tool, const char *path, lm_disk_t *disk,
    int *fd);

/* lm_image_open without the size line, for a command whose stdout is a
 * trace or report of its own. */
int lm_image_open_quiet(const char *tool, const char *path, lm_disk_t *disk,
    int *fd);

/*
 * Reads and validates the label of `disk`; on failure prints a message
 * naming `tool` and `path` on stderr and returns -1.
 */
int lm_image_read_label(const char *tool, const char *path,
    const lm_disk_t *disk, lm_disk_label_t *label);

/*
 * Finds the partition named `name` in `label` and stores its index; else
 * prints a message naming `tool` and `path` on stderr and returns -1.
 */
int lm_image_find_partition(const char *tool, const char *path,
    const lm_disk_label_t *label, const char *name, uint32_t *index);

/* Prints a label string in double quotes, escaping all but printable
 * ASCII. */
void lm_image_print_string(const lm_disk_label_t *label, lm_disk_string_t s);

#endif
