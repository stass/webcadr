/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The seeded run of the C reader's rule test (make check-seeded): built
 * with LM_STATE_SEEDED, the reader leaves out the check of RULE, and this
 * runs that rule's samples from DIR (tests/fuzz/state-image-seeds). It
 * exits 0 when the test still passes, every sample rejected with RULE,
 * which means the seed was not caught, and 1 when the test fails, as it
 * must. A crash also fails the test.
 *
 *   state-image-seeded DIR RULE
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm/state_image.h"

#define IMAGE_MAX (1u << 24)

static uint8_t image[IMAGE_MAX];

int
main(int argc, char **argv)
{
	char path[1024], line[256];
	FILE *manifest;
	int samples = 0, still_rejected = 0;

	if (argc != 3 || snprintf(path, sizeof path, "%s/MANIFEST", argv[1]) >= (int)sizeof path ||
	    (manifest = fopen(path, "r")) == NULL) {
		fprintf(stderr, "usage: state-image-seeded DIR RULE\n");
		return 2;
	}
	for (int r = 0; r < LM_STATE_RULES; r++)
		if (strcmp(lm_state_rule_name((lm_state_rule_t)r), argv[2]) == 0)
			lm_state_seed_skip = (lm_state_rule_t)r;
	while (fgets(line, sizeof line, manifest) != NULL) {
		char name[128], rule[16], limit[32];
		lm_state_bounds_t bounds = { .limit = UINT64_MAX, .frames = 4, .disk_blocks = 8 };
		lm_state_view_t view;
		size_t size;
		FILE *f;

		if (sscanf(line, "%127s %15s %31s", name, rule, limit) != 3)
			return 2;
		if (strcmp(rule, argv[2]) != 0)
			continue;
		if (strcmp(limit, "-") != 0)
			bounds.limit = strtoull(limit, NULL, 10);
		if (snprintf(path, sizeof path, "%s/%s.lmstate", argv[1], name) >= (int)sizeof path ||
		    (f = fopen(path, "rb")) == NULL)
			return 2;
		size = fread(image, 1, sizeof image, f);
		fclose(f);
		samples++;
		if (strcmp(lm_state_rule_name(lm_state_image_read(image, size, &bounds, &view)), rule) == 0)
			still_rejected++;
	}
	fclose(manifest);
	if (samples == 0)
		return 2;
	return still_rejected == samples ? 0 : 1;
}
