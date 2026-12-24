// SPDX-License-Identifier: GPL-3.0-or-later
// A file is written as .tmp and then moved over .txt, so that a good copy is on the volume at every step.
// A failed call never counts as "no file": nothing is deleted or overwritten on the strength of one.
#include "store.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "kode.h"

#define FLASH "flash/remote_dot"
#define SD "sd/remote_dot"
// The longest remote_format can give is under 300 KB: 48 buttons of two signals of 512 durations.
#define TEXT_MAX (300 * 1024)
#define PATH_MAX_LEN 40   // "flash/remote_dot/xxxxxxxx.txt" and room to spare

typedef enum { FOUND, ABSENT, BAD, FAILED } State;   // BAD: read, but not a remote
typedef struct { char file[9]; bool txt, tmp, old; } Entry;

static void path_of(char path[PATH_MAX_LEN], const char *dir, const char *file, const char *end)
{
    snprintf(path, PATH_MAX_LEN, "%s/%.8s.%s", dir, file, end);
}

static State there(const char *path)
{
    if (kode_file_exists(path)) return FOUND;
    return *kode_error() ? FAILED : ABSENT;
}

// A copy of the file's bytes, to be freed; NULL unless the state is FOUND.
static uint8_t *copy_file(const char *path, uint32_t *len, State *state)
{
    const uint8_t *bytes = kode_file_read_bytes(path, len);
    if (!bytes) {
        *state = there(path) == ABSENT ? ABSENT : FAILED;
        return NULL;
    }
    uint8_t *copy = malloc(*len ? *len : 1);
    if (copy) memcpy(copy, bytes, *len);
    *state = copy ? FOUND : FAILED;
    return copy;
}

static State read_remote(const char *dir, const char *file, const char *end, Remote *r)
{
    char path[PATH_MAX_LEN];
    path_of(path, dir, file, end);
    uint32_t len;
    const uint8_t *bytes = kode_file_read_bytes(path, &len);
    if (!bytes) return there(path) == ABSENT ? ABSENT : FAILED;
    if (!remote_parse(r, (const char *)bytes, len)) return BAD;
    snprintf(r->file, sizeof r->file, "%.8s", file);
    return FOUND;
}

// Whether the file gives back exactly these bytes. A volume may take a file and not return all of it.
static bool reads_back(const char *path, const void *data, uint32_t len)
{
    uint32_t got;
    const uint8_t *bytes = kode_file_read_bytes(path, &got);
    return bytes && got == len && !memcmp(bytes, data, len);
}

// Out of the way but kept, under the one other name a remote has, which the scan passes by. It takes the
// place of one put there before, which goes only once that has worked. A .bak with no .old beside it is
// what a power cut left of an earlier one, and stays.
static bool put_aside(const char *dir, const char *file, const char *path)
{
    char old[PATH_MAX_LEN], before[PATH_MAX_LEN];
    path_of(old, dir, file, "old");
    path_of(before, dir, file, "bak");
    bool replaced = there(old) != ABSENT;
    if (replaced) {   // a move does not replace
        kode_file_delete(before);
        if (!kode_file_move(old, before)) return false;
    }
    bool moved = kode_file_move(path, old);
    if (replaced && moved) kode_file_delete(before);
    else if (replaced) kode_file_move(before, old);
    return moved;
}

// Replaces <file>.txt in dir. scratch is overwritten.
static bool put(const char *dir, const char *file, const void *data, uint32_t len, Remote *scratch)
{
    char txt[PATH_MAX_LEN], tmp[PATH_MAX_LEN];
    path_of(txt, dir, file, "txt");
    path_of(tmp, dir, file, "tmp");
    State old = there(txt);
    if (old == FAILED) return false;
    // internal storage's own file, there and not to be had back: never destroyed outright
    bool own = !strcmp(dir, FLASH);
    State kept = own && old == FOUND ? read_remote(dir, file, "txt", scratch) : FOUND;
    bool lost = kept != FOUND, unread = kept == FAILED;   // unread: nothing else is known to hold what it holds
    if (old == ABSENT || lost) {
        // a complete .tmp is then the only copy: put it in place before writing over that name
        State left = read_remote(dir, file, "tmp", scratch);
        if (left == FAILED && !own) return false;
        // one that is all there is moves aside first: writing over it could leave neither
        if (left == FAILED && old == ABSENT && !put_aside(dir, file, tmp)) return false;
        if (left == FOUND) {
            // if it cannot be moved, a damaged one is deleted and an unread one stays, with the save not made
            if (lost && !put_aside(dir, file, txt) && (unread || !kode_file_delete(txt))) return false;
            if (!kode_file_move(tmp, txt)) return false;
            old = FOUND;
            lost = unread = false;
        }
    }
    // the old file goes only once the new one has been read back whole
    if (!kode_file_write_bytes(tmp, data, len) || !reads_back(tmp, data, len)) {
        kode_file_delete(tmp);   // or it would be in the way at every start
        return false;
    }
    if (old == FOUND && !(lost && put_aside(dir, file, txt)) && (unread || !kode_file_delete(txt))) {
        kode_file_delete(tmp);   // a save that says it failed must not come back at the next start
        return false;
    }
    return kode_file_move(tmp, txt);
}

static bool remove_file(const char *path)
{
    return kode_file_delete(path) || there(path) == ABSENT;
}

// The .tmp goes first: left behind alone, it would bring the remote back.
static bool remove_remote(const char *dir, const char *file)
{
    char txt[PATH_MAX_LEN], tmp[PATH_MAX_LEN], old[PATH_MAX_LEN], before[PATH_MAX_LEN];
    path_of(txt, dir, file, "txt");
    path_of(tmp, dir, file, "tmp");
    path_of(old, dir, file, "old");
    path_of(before, dir, file, "bak");
    return remove_file(before) && remove_file(old) && remove_file(tmp) && remove_file(txt);
}

static bool is_name(const char *file)
{
    return strspn(file, "0123456789abcdef") == 8;
}

// Every remote file name in the folder, gathered before anything changes it: a change moves the pages.
static bool scan(const char *dir, Entry **out, int *count)
{
    Entry *entries = NULL;
    int n = 0, room = 0;
    for (uint32_t skip = 0;;) {
        const kode_file_list_t *list = kode_file_list_from(dir, skip);
        if (*kode_error()) goto failed;
        for (uint32_t i = 0; i < list->count; i++) {
            const char *name = list->entries[i].name;
            if (list->entries[i].is_folder || strlen(name) != 12 || !is_name(name)) continue;
            bool txt = !strcmp(name + 8, ".txt"), tmp = !strcmp(name + 8, ".tmp"), old = !strcmp(name + 8, ".old");
            if (!txt && !tmp && !old) continue;
            int at = 0;
            while (at < n && memcmp(entries[at].file, name, 8)) at++;
            if (at == n) {
                if (n == room) {
                    Entry *more = realloc(entries, (size_t)(room + 32) * sizeof *more);
                    if (!more) goto failed;
                    entries = more;
                    room += 32;
                }
                entries[n] = (Entry){0};
                memcpy(entries[n++].file, name, 8);
            }
            entries[at].txt |= txt;
            entries[at].tmp |= tmp;
            entries[at].old |= old;
        }
        skip += list->count;
        if (!list->more || !list->count) break;
    }
    *out = entries;
    *count = n;
    return true;
failed:
    free(entries);
    *out = NULL;
    *count = 0;
    return false;
}

// Deals with a .tmp left by an interrupted write. false when it may hold data and could not be moved or read.
static bool recover(const char *dir, Entry *e, Remote *scratch)
{
    if (!e->tmp) return true;
    char txt[PATH_MAX_LEN], tmp[PATH_MAX_LEN];
    path_of(txt, dir, e->file, "txt");
    path_of(tmp, dir, e->file, "tmp");
    State left = read_remote(dir, e->file, "tmp", scratch);
    if (left == FAILED) return e->txt;   // beside a .txt it is left alone, and nothing is wrong
    if (e->txt) {
        State kept = left == FOUND ? read_remote(dir, e->file, "txt", scratch) : FOUND;
        if (kept == FOUND) kode_file_delete(tmp);   // stale, or not a good copy itself
        if (kept != BAD) return true;               // one that only cannot be read stays, and so does the .tmp
        if (!kode_file_delete(txt)) return false;   // damaged: the .tmp is the only good copy
        e->txt = false;
    }
    if (left == BAD) {
        kode_file_delete(tmp);
    } else if (left == FOUND) {
        if (!kode_file_move(tmp, txt)) return false;
        e->txt = true;
        e->tmp = false;
    }
    return true;
}

// The remote of an entry: its .txt, or the .tmp that could not be moved into place.
static State read_entry(const char *dir, const Entry *e, Remote *r)
{
    State state = read_remote(dir, e->file, e->txt ? "txt" : "tmp", r);
    return state == BAD && !e->txt ? ABSENT : state;
}

// Keeps lib sorted and at most cap long. *spare comes back holding whatever was left out, or NULL.
static void insert(Library *lib, int cap, Remote **spare)
{
    Remote *r = *spare;
    int at = lib->count;
    while (at && (r->order < lib->items[at - 1]->order ||
                  (r->order == lib->items[at - 1]->order && strcmp(r->file, lib->items[at - 1]->file) < 0)))
        at--;
    if (at >= cap) return;
    *spare = lib->count == cap ? lib->items[--lib->count] : NULL;
    memmove(&lib->items[at + 1], &lib->items[at], (size_t)(lib->count - at) * sizeof lib->items[0]);
    lib->items[at] = r;
    lib->count++;
}

// The card's copy of a remote, read into r.
static bool card_copy(const char *file, Remote *r)
{
    return read_remote(SD, file, "txt", r) == FOUND || read_remote(SD, file, "tmp", r) == FOUND;
}

// false when there is no card. With a card that has no usable folder, *failed is set too.
static bool card_ready(bool *failed)
{
    if (kode_file_create_folder(SD)) return true;
    if (kode_file_exists("sd")) *failed = true;
    return false;
}

static Entry *scan_card(int *count, Remote *scratch, bool *failed)
{
    Entry *entries;
    if (!scan(SD, &entries, count)) *failed = true;
    for (int i = 0; i < *count; i++)
        if (!recover(SD, &entries[i], scratch)) *failed = true;
    return entries;
}

static bool backup_outside(const Library *lib, const Entry *entries, int count, Remote *scratch)
{
    for (int i = 0; i < count; i++) {
        int at = 0;
        while (at < lib->count && strcmp(lib->items[at]->file, entries[i].file)) at++;
        if (at == lib->count && read_entry(SD, &entries[i], scratch) == FOUND) return true;
    }
    return false;
}

static bool in_library(const Library *lib, const char *file)
{
    for (int i = 0; i < lib->count; i++)
        if (!strcmp(lib->items[i]->file, file)) return true;
    return false;
}

// What store_restore would put on flash for this entry, read into r: ABSENT when nothing should change.
// A flash file that parses is left alone; a complete .tmp beside a damaged, unreadable or missing .txt is
// finished instead of the backup, being the newer of the two.
static State restorable(const Entry *e, Remote *r, bool *backup_failed)
{
    State txt = read_remote(FLASH, e->file, "txt", r);
    if (txt == FOUND) return ABSENT;
    State tmp = read_remote(FLASH, e->file, "tmp", r);
    if (tmp == FOUND) return tmp;
    State backup = read_entry(SD, e, r);
    if (backup == FOUND) return backup;
    if (backup == FAILED) *backup_failed = true;
    // what cannot be read here and the card cannot replace
    return txt == FAILED || tmp == FAILED ? FAILED : ABSENT;
}

// Puts e's remote on flash, in the same order as a save. scratch is overwritten.
static bool restore_one(const Entry *e, Remote *scratch, bool *backup_failed)
{
    char txt[PATH_MAX_LEN], tmp[PATH_MAX_LEN], from[PATH_MAX_LEN];
    path_of(txt, FLASH, e->file, "txt");
    path_of(tmp, FLASH, e->file, "tmp");
    path_of(from, SD, e->file, e->txt ? "txt" : "tmp");
    if (read_remote(FLASH, e->file, "tmp", scratch) == FOUND) {
        State kept = read_remote(FLASH, e->file, "txt", scratch);
        if (kept == FAILED && !put_aside(FLASH, e->file, txt)) return false;
        if (kept == BAD) put_aside(FLASH, e->file, txt);
        return remove_file(txt) && kode_file_move(tmp, txt);
    }
    uint32_t len;
    State state;
    uint8_t *data = copy_file(from, &len, &state);
    if (!data) *backup_failed = true;
    bool ok = data && remote_parse(scratch, (const char *)data, len) && put(FLASH, e->file, data, len, scratch);
    free(data);
    return ok;
}

bool store_new_file(char file[9])
{
    for (int tries = 0; tries < 16; tries++) {
        snprintf(file, 9, "%08" PRIx32, kode_random(0, UINT32_MAX));
        char path[PATH_MAX_LEN];
        bool used = false;
        const char *const ends[] = {"txt", "tmp"};
        for (int i = 0; i < 2 && !used; i++) {
            path_of(path, FLASH, file, ends[i]);
            used = there(path) != ABSENT;
            // a card that cannot be asked, or is not there, does not block the name
            path_of(path, SD, file, ends[i]);
            used = used || there(path) == FOUND;
        }
        if (!used) return true;
    }
    file[0] = 0;
    return false;
}

StoreResult store_load(Library *lib)
{
    StoreResult result = {.ok = true};
    kode_file_create_folder(FLASH);   // if it is not there afterwards, the listing fails
    Entry *entries;
    int count;
    if (!scan(FLASH, &entries, &count)) result.ok = false;
    Remote *spare = NULL;
    for (int i = 0; i < count; i++) {
        if (!spare && !(spare = calloc(1, sizeof *spare))) {
            result.ok = false;
            free(entries);
            return result;
        }
        // All that is left may be a file that was moved aside: the card's copy, if it has one, is loaded.
        if (!entries[i].txt && !entries[i].tmp) {
            if (card_copy(entries[i].file, spare)) {
                result.from_card = true;
                insert(lib, REMOTES_MAX, &spare);
            }
            continue;
        }
        bool sound = recover(FLASH, &entries[i], spare);
        State state = read_entry(FLASH, &entries[i], spare);
        if (state == BAD || state == FAILED) {
            // A finished .tmp beside it, else the card's copy, stands in. The file itself stays as it is.
            if (entries[i].txt && read_remote(FLASH, entries[i].file, "tmp", spare) == FOUND) {
                state = FOUND;
                sound = true;
            } else if (card_copy(entries[i].file, spare)) {
                state = FOUND;
                sound = true;
                result.from_card = true;
            } else if (state == FAILED && !entries[i].txt) {
                continue;   // a .tmp left alone that cannot be read: kept for when it can be
            }
        }
        if (!sound) result.ok = false;
        if (state == FOUND) insert(lib, REMOTES_MAX, &spare);
        else if (state == BAD) result.damaged++;
        else if (state == FAILED) result.ok = false;
    }
    free(spare);
    free(entries);
    StoreResult synced = store_sync(lib);
    result.backup_failed = synced.backup_failed;
    result.can_restore = synced.can_restore;
    return result;
}

StoreResult store_save(const Remote *r)
{
    StoreResult result = {0};
    char *text = malloc(TEXT_MAX);
    Remote *scratch = calloc(1, sizeof *scratch);
    // never replace a file with text that could not be loaded again
    size_t len = text && scratch && is_name(r->file) ? remote_format(r, text, TEXT_MAX) : 0;
    if (len && remote_parse(scratch, text, len)) {
        kode_file_create_folder(FLASH);
        result.ok = put(FLASH, r->file, text, (uint32_t)len, scratch);
        if (result.ok && card_ready(&result.backup_failed))
            result.backup_failed = !put(SD, r->file, text, (uint32_t)len, scratch);
    }
    free(scratch);
    free(text);
    return result;
}

StoreResult store_sync(const Library *lib)
{
    StoreResult result = {.ok = true};
    if (!card_ready(&result.backup_failed)) return result;
    Remote *scratch = calloc(1, sizeof *scratch);
    if (!scratch) {
        result.ok = false;
        result.backup_failed = true;
        return result;
    }
    int count;
    Entry *entries = scan_card(&count, scratch, &result.backup_failed);
    for (int i = 0; i < lib->count; i++) {
        const char *file = lib->items[i]->file;
        char path[PATH_MAX_LEN];
        path_of(path, FLASH, file, "txt");
        uint32_t len, old_len;
        State state, old_state;
        uint8_t *data = copy_file(path, &len, &state);
        // one the card holds whole needs nothing from here
        if (state == FAILED && !card_copy(file, scratch)) {
            result.ok = false;
            result.backup_failed = true;
        }
        // a damaged flash file never replaces a backup
        if (data && remote_parse(scratch, (const char *)data, len)) {
            path_of(path, SD, file, "txt");
            uint8_t *old = copy_file(path, &old_len, &old_state);
            bool same = old && old_len == len && !memcmp(old, data, len);
            free(old);
            if (old_state == FAILED || (!same && !put(SD, file, data, len, scratch))) result.backup_failed = true;
        }
        free(data);
    }
    result.can_restore = backup_outside(lib, entries, count, scratch);
    free(entries);
    free(scratch);
    return result;
}

// A remote brought back may repeat the name, or the place on Home, of one made since. It gets a free one.
static bool settle(Remote *r, const Library *lib)
{
    bool changed = false;
    char name[LABEL_MAX];
    memcpy(name, r->name, sizeof name);
    for (int number = 2, i = 0; i < lib->count; i++) {
        if (strcasecmp(lib->items[i]->name, r->name)) continue;
        char end[16];
        int length = snprintf(end, sizeof end, " %d", number++);
        snprintf(r->name, sizeof r->name, "%.*s%s", LABEL_MAX - 1 - length, name, end);
        changed = true;
        i = -1;   // against all of them again
    }
    uint32_t last = 0;
    bool taken = false;
    for (int i = 0; i < lib->count; i++) {
        taken |= lib->items[i]->order == r->order;
        if (lib->items[i]->order > last) last = lib->items[i]->order;
    }
    if (taken) r->order = last + 1;
    return changed || taken;
}

// Saves what settle changed. If that fails the remote keeps what its file says.
static void settle_and_save(Remote *r, const Library *lib, bool *backup_failed)
{
    char name[LABEL_MAX];
    uint32_t order = r->order;
    memcpy(name, r->name, sizeof name);
    if (!settle(r, lib)) return;
    StoreResult saved = store_save(r);
    *backup_failed |= saved.backup_failed;
    if (!saved.ok) {
        memcpy(r->name, name, sizeof name);
        r->order = order;
    }
}

StoreResult store_restore(Library *lib)
{
    StoreResult result = {0};
    if (!card_ready(&result.backup_failed)) {
        result.no_card = !result.backup_failed;
        return result;
    }
    Remote *spare = calloc(1, sizeof *spare);
    if (!spare) return result;
    result.ok = true;
    kode_file_create_folder(FLASH);
    int count;
    Entry *entries = scan_card(&count, spare, &result.backup_failed);
    if (!entries && result.backup_failed) result.ok = false;   // the card could not be listed

    Library found = {0};
    for (int i = 0; i < count; i++) {
        if (in_library(lib, entries[i].file)) continue;
        if (!spare && !(spare = calloc(1, sizeof *spare))) {
            result.ok = false;
            break;
        }
        State state = restorable(&entries[i], spare, &result.backup_failed);
        if (state == FOUND) insert(&found, REMOTES_MAX - lib->count, &spare);
        else if (state == FAILED) result.ok = false;
    }
    if (!spare) spare = calloc(1, sizeof *spare);

    for (int i = 0; i < found.count; i++) {
        Remote *r = found.items[i];
        int at = 0;
        while (memcmp(entries[at].file, r->file, 8)) at++;
        if (spare && restore_one(&entries[at], spare, &result.backup_failed)) {
            settle_and_save(r, lib, &result.backup_failed);
            insert(lib, REMOTES_MAX, &r);
        } else {
            result.ok = false;
        }
        free(r);   // NULL once it is in the library
    }
    if (spare) result.can_restore = backup_outside(lib, entries, count, spare);
    free(entries);
    free(spare);
    return result;
}

StoreResult store_delete(const Remote *r)
{
    StoreResult result = {0};
    if (!is_name(r->file)) return result;
    result.ok = remove_remote(FLASH, r->file);
    // while the remote is still on flash, its backup stays
    bool card = result.ok && card_ready(&result.backup_failed);
    if (card) result.backup_failed = !remove_remote(SD, r->file);
    result.backup_kept = result.ok && (!card || result.backup_failed);
    return result;
}
