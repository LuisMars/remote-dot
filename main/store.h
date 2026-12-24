// SPDX-License-Identifier: GPL-3.0-or-later
// Remotes on internal storage, one text file each, with a backup on the microSD card.
// The calls block, so they belong in a worker task.
#pragma once

#include "remote.h"

typedef struct { int count; Remote *items[REMOTES_MAX]; } Library;   // items from calloc, sorted by order, then file

// ok: the internal storage part worked. damaged: files store_load skipped and kept.
// backup_failed: a card is in and a copy failed. can_restore: the card has a remote the library lacks.
// backup_kept: a delete could not remove the card's copy, there being no card or a failure.
// no_card: a restore found none to read from. from_card: store_load took one from the card's copy, the Dot's
// own not being readable; it may be older.
typedef struct { bool ok; int damaged; bool backup_failed, can_restore, backup_kept, no_card, from_card; } StoreResult;

// 8 random lowercase hex digits, unused on flash and SD; false, and "", when no free name can be told.
bool store_new_file(char file[9]);
StoreResult store_load(Library *lib);          // lib starts zeroed; creates the folder, recovers, loads, syncs
StoreResult store_save(const Remote *r);       // flash, then SD
StoreResult store_sync(const Library *lib);    // flash to SD where missing or different
StoreResult store_restore(Library *lib);       // SD to flash, only where flash has no good file; not ok without a card
StoreResult store_delete(const Remote *r);     // flash and SD
