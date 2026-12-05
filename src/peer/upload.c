/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The upload store (docs/chaosnet-peer.md section 6.3): entries appended
 * in the order the host adds them, each checked against the rules of
 * sections 6.1, 6.3 and 10 before it enters the table.
 */

#include "lm/upload.h"

static const lm_upload_file_t *
file_at(const lm_store_t *store, uint32_t index)
{
	const lm_upload_t *upload = store->ctx;

	return index < store->count ? &upload->files[index] : NULL;
}

static lm_store_entry_t
upload_entry(const lm_store_t *store, uint32_t index)
{
	const lm_upload_file_t *f = file_at(store, index);

	if (f == NULL)
		return (lm_store_entry_t){.name = ""};
	return (lm_store_entry_t){.name = f->name, .name_len = f->name_len, .length = f->length,
	                          .mtime = f->mtime, .qfasl = f->qfasl};
}

static lm_store_read_t
upload_read(const lm_store_t *store, uint32_t index, uint32_t offset, uint32_t count, uint8_t *dst)
{
	const lm_upload_file_t *f = file_at(store, index);

	if (f == NULL || offset > f->length || count > f->length - offset)
		return LM_STORE_FAILED;
	for (uint32_t i = 0; i < count; i++)
		dst[i] = f->bytes[offset + i];
	return LM_STORE_BYTES;
}

void
lm_upload_open(lm_upload_t *upload)
{
	upload->store = (lm_store_t){.ctx = upload, .entry = upload_entry, .read = upload_read};
	upload->total = 0;
}

lm_upload_error_t
lm_upload_check(const lm_upload_t *upload, const char *name, size_t name_len, size_t length, uint64_t mtime)
{
	const lm_store_t *store = &upload->store;

	/* One component under the name rules, as the guest would ask for it, and not hidden. */
	if (!lm_store_name_valid(name, name_len) || name[0] == '.')
		return LM_UPLOAD_BAD_NAME;
	for (size_t i = 0; i < name_len; i++)
		if (name[i] == '/')
			return LM_UPLOAD_BAD_NAME;
	if (lm_store_find(store, name, name_len) >= 0)
		return LM_UPLOAD_DUPLICATE;
	if (length > LM_STORE_ENTRY_SIZE_MAX)
		return LM_UPLOAD_TOO_LARGE;
	if (store->count == LM_UPLOAD_FILES_MAX)
		return LM_UPLOAD_TOO_MANY;
	if (length > LM_UPLOAD_TOTAL_MAX - upload->total)
		return LM_UPLOAD_TOTAL;
	if (mtime >= LM_STORE_MTIME_LIMIT)
		return LM_UPLOAD_BAD_TIME;
	return LM_UPLOAD_OK;
}

lm_upload_error_t
lm_upload_add(lm_upload_t *upload, const char *name, size_t name_len, const uint8_t *bytes,
              size_t length, uint64_t mtime)
{
	lm_store_t *store = &upload->store;
	lm_upload_file_t *f;
	lm_upload_error_t refused = lm_upload_check(upload, name, name_len, length, mtime);

	if (refused != LM_UPLOAD_OK)
		return refused;
	f = &upload->files[store->count];
	for (size_t i = 0; i < name_len; i++)
		f->name[i] = name[i];
	f->name_len = (uint32_t)name_len;
	f->bytes = bytes;
	f->length = (uint32_t)length;
	f->mtime = mtime;
	f->qfasl = lm_store_qfasl(bytes, length);
	upload->total += length;
	/* Last: the entry is complete before the table shows it. */
	store->count++;
	return LM_UPLOAD_OK;
}

const char *
lm_upload_strerror(lm_upload_error_t error)
{
	switch (error) {
	case LM_UPLOAD_OK:        return "added";
	case LM_UPLOAD_BAD_NAME:  return "the name is not one component of characters 041-176 that does not start with '.'";
	case LM_UPLOAD_DUPLICATE: return "a file of that name, ignoring case, is uploaded already";
	case LM_UPLOAD_TOO_LARGE: return "the file is over 16 MiB";
	case LM_UPLOAD_TOO_MANY:  return "256 files are uploaded already";
	case LM_UPLOAD_TOTAL:     return "the uploads would pass 64 MiB in all";
	case LM_UPLOAD_BAD_TIME:  return "the modification time is not before 2100";
	}
	return "unknown error";
}
