/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* Printing name words for the tools' reports (names.h). */

#include <inttypes.h>

#include "lm/objects.h"
#include "names.h"

void
lm_print_name(FILE *out, lm_word_reader_t reader, lm_q_t name)
{
	uint8_t text[LM_NAME_MAX_PRINTED];
	uint32_t length;
	lm_obj_error_t error = lm_obj_print_name(reader, name, text,
	    LM_NAME_MAX_PRINTED, &length);

	if (error != LM_OBJ_OK) {
		fprintf(out, "dtp %" PRIo32 " pointer %" PRIo32, lm_q_data_type(name),
		    lm_q_pointer(name));
		if (error != LM_OBJ_ENOT_SYMBOL)
			fprintf(out, " (print name: %s)", lm_obj_strerror(error));
		return;
	}
	for (uint32_t i = 0; i < length && i < LM_NAME_MAX_PRINTED; i++) {
		if (text[i] < 0x20 || text[i] > 0x7e || text[i] == '\\')
			fprintf(out, "\\%03o", text[i]);
		else
			fputc(text[i], out);
	}
	if (length > LM_NAME_MAX_PRINTED)
		fprintf(out, " ... (%" PRIu32 " characters)", length);
}
