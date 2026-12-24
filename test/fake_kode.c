// SPDX-License-Identifier: GPL-3.0-or-later
// The SDK's file calls over two folders, flash/ and sd/, in a temporary directory.
#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 700
#include <assert.h>
#include <dirent.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "kode.h"

static char root[64], error[128];
static bool card = true, power_cut;
static int calls, fail_at;
static const char *unreadable;
static bool bad_table;   // internal files over 4 KB cannot be read
static bool card_short;  // the card gives back half of what was last written
static bool no_memory;
static bool full;       // internal storage takes nothing more
static bool stuck;      // and moves nothing

static int remove_one(const char *path, const struct stat *st, int type, struct FTW *ftw)
{
    (void)st, (void)type, (void)ftw;
    return remove(path);
}

static void cleanup(void)
{
    if (nftw(root, remove_one, 8, FTW_DEPTH | FTW_PHYS)) perror("cleanup");
}

void fake_real(const char *path, char *out, size_t cap)
{
    assert((size_t)snprintf(out, cap, "%s/%s", root, path) < cap);
}

// Both volumes empty, the card in, no failure planned.
void fake_reset(void)
{
    if (root[0]) cleanup();
    else atexit(cleanup);
    strcpy(root, "/tmp/remote-dot-XXXXXX");
    assert(mkdtemp(root));
    char path[256];
    fake_real("flash", path, sizeof path);
    assert(!mkdir(path, 0700));
    fake_real("sd", path, sizeof path);
    assert(!mkdir(path, 0700));
    card = true;
    power_cut = false;
    calls = fail_at = 0;
    unreadable = NULL;
    bad_table = card_short = no_memory = false;
    full = stuck = false;
}

void fake_bad_table(bool on) { bad_table = on; }
void fake_card_short(bool on) { card_short = on; }
void fake_oom(bool on) { no_memory = on; }

// test.sh links with --wrap=realloc, which is what a scan grows its list with
void *__real_realloc(void *p, size_t size);
void *__wrap_realloc(void *p, size_t size) { return no_memory ? NULL : __real_realloc(p, size); }
void fake_full(bool on) { full = on; }
void fake_no_move(bool on) { stuck = on; }

void fake_card(bool in) { card = in; }

// The nth file call from now fails; with forever, so does every later one. 0 stops failing.
void fake_fail(int n, bool forever)
{
    calls = 0;
    fail_at = n;
    power_cut = forever;
}

int fake_calls(void) { return calls; }

// Reads of this one file fail; NULL for none.
void fake_unreadable(const char *path) { unreadable = path; }

static bool fails(const char *why)
{
    snprintf(error, sizeof error, "%s", why);
    return false;
}

// Counts the call and clears the error; false when this call must fail.
static bool enter(const char *path, char *real, size_t cap)
{
    error[0] = 0;
    calls++;
    fake_real(path, real, cap);
    if (fail_at && (calls == fail_at || (power_cut && calls > fail_at))) return fails("injected failure");
    if (!card && !strncmp(path, "sd", 2)) return fails("the volume is not there or the call failed");
    return true;
}

const char *kode_error(void) { return error; }

uint32_t kode_random(uint32_t min, uint32_t max)
{
    static uint32_t seed = 7;
    seed = seed * 1103515245u + 12345u;
    uint64_t span = (uint64_t)max - min + 1;
    return min + (uint32_t)(seed % span);
}

const uint8_t *kode_file_read_bytes(const char *path, uint32_t *len)
{
    static uint8_t *buffer;
    char real[256];
    *len = 0;
    // one buffer, as on the device: the previous read is gone
    free(buffer);
    buffer = NULL;
    if (!enter(path, real, sizeof real)) return NULL;
    if (unreadable && !strcmp(path, unreadable)) {
        fails("the volume is not there or the call failed");
        return NULL;
    }
    FILE *f = fopen(real, "rb");
    if (!f) {
        fails("no such file");
        return NULL;
    }
    assert(!fseek(f, 0, SEEK_END));
    long size = ftell(f);
    rewind(f);
    buffer = malloc((size_t)size + 1);
    assert(buffer && fread(buffer, 1, (size_t)size, f) == (size_t)size);
    fclose(f);
    *len = (uint32_t)size;
    if (bad_table && size > 4096 && !strncmp(path, "flash", 5)) {
        *len = 0;
        fails("the volume is not there or the call failed");
        return NULL;
    }
    if (card_short && !strncmp(path, "sd", 2) && strstr(path, ".tmp")) *len /= 2;
    return buffer;
}

bool kode_file_write_bytes(const char *path, const void *data, uint32_t len)
{
    char real[256];
    bool ok = enter(path, real, sizeof real);
    if (!ok && !card && !strncmp(path, "sd", 2)) return false;
    if (ok && full && !strncmp(path, "flash", 5)) ok = fails("no space left");
    FILE *f = fopen(real, "wb");
    if (!f) return fails("the folder above does not exist");
    // a failed write leaves the file cut
    size_t n = ok ? len : len / 2;
    assert(fwrite(data, 1, n, f) == n && !fclose(f));
    return ok;
}

bool kode_file_exists(const char *path)
{
    char real[256];
    struct stat st;
    return enter(path, real, sizeof real) && !stat(real, &st);
}

const kode_file_list_t *kode_file_list_from(const char *folder, uint32_t skip)
{
    static kode_file_list_t list;
    char real[256];
    memset(&list, 0, sizeof list);
    if (!enter(folder, real, sizeof real)) return &list;
    struct dirent **names;
    int n = scandir(real, &names, NULL, alphasort);
    if (n < 0) {
        fails("no such folder");
        return &list;
    }
    uint32_t seen = 0;
    for (int i = 0; i < n; i++) {
        const char *name = names[i]->d_name;
        if (strcmp(name, ".") && strcmp(name, "..") && seen++ >= skip) {
            if (list.count < KODE_FILE_LIST_MAX) {
                kode_file_entry_t *e = &list.entries[list.count++];
                snprintf(e->name, sizeof e->name, "%.63s", name);
                e->is_folder = names[i]->d_type == DT_DIR;
            } else {
                list.more = true;
            }
        }
        free(names[i]);
    }
    free(names);
    return &list;
}

bool kode_file_delete(const char *path)
{
    char real[256];
    if (!enter(path, real, sizeof real)) return false;
    return !remove(real) || fails("no such file");
}

bool kode_file_create_folder(const char *path)
{
    char real[256];
    struct stat st;
    if (!enter(path, real, sizeof real)) return false;
    if (!stat(real, &st)) return S_ISDIR(st.st_mode) || fails("already exists");
    return !mkdir(real, 0700) || fails("the folder above does not exist");
}

bool kode_file_move(const char *from, const char *to)
{
    char a[256], b[256];
    if (!enter(from, a, sizeof a)) return false;
    if (stuck && !strncmp(from, "flash", 5)) return fails("the move failed");
    fake_real(to, b, sizeof b);
    if (!access(b, F_OK)) return fails("already exists");
    return !rename(a, b) || fails("no such file");
}
