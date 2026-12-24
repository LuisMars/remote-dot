// SPDX-License-Identifier: GPL-3.0-or-later
// The part of the SDK's kode.h (v0.1.5) that store.c uses, for the PC tests. fake_kode.c implements it.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define KODE_FILE_NAME_MAX 64U
#define KODE_FILE_LIST_MAX 24U

typedef struct { char name[KODE_FILE_NAME_MAX]; bool is_folder; uint32_t size; } kode_file_entry_t;
typedef struct { uint32_t count; bool more; kode_file_entry_t entries[KODE_FILE_LIST_MAX]; } kode_file_list_t;

const char *kode_error(void);
uint32_t kode_random(uint32_t min, uint32_t max);
const uint8_t *kode_file_read_bytes(const char *path, uint32_t *len);
bool kode_file_write_bytes(const char *path, const void *data, uint32_t len);
bool kode_file_exists(const char *path);
const kode_file_list_t *kode_file_list_from(const char *folder, uint32_t skip);
bool kode_file_delete(const char *path);
bool kode_file_create_folder(const char *path);
bool kode_file_move(const char *from, const char *to);
