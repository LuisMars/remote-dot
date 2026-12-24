// SPDX-License-Identifier: GPL-3.0-or-later
// The app on a native LVGL display, with sample remotes and fake IR. No hardware, no files.
#include "app.h"
#include "rest.h"
#include "skin.h"
#include "lvgl.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KNOWN_TAG "04:A2:3B:91"   // the TV's

static uint32_t pixels[SCREEN_H][SCREEN_W];
static unsigned char rgb[SCREEN_H][SCREEN_W][3];
static bool changed;
static lv_indev_t *pointer;
static lv_indev_data_t sample;
static Job job;
static Answer answer;
static int latency;      // ms until the pending job answers; 0 when nothing is due
static bool listening;
static unsigned char dimmed[SCREEN_H][SCREEN_W][3];
// Saving the screen, on a clock of its own that D makes run ten times as fast. The panel is the picture.
static Saver saver;
static uint32_t rest_ms, rest_speed = 1;
static uint8_t level = 100, shown = 100;   // per cent, asked for and drawn
static bool asleep;

static bool panel_sleep(bool off) { asleep = off; return true; }
static bool panel_brightness(uint8_t percent) { level = percent; return true; }
static void panel_dark(void) { feel(FEEL_IDLE); }
static void panel_key(int key, bool pressed) { ui_key((Key)key, pressed); }
static bool key_sends(int key) { return ui_key_sends((Key)key); }
static const Panel PANEL = {panel_sleep, panel_brightness, panel_dark, panel_key, key_sends};

// An NEC frame for code. A valid one carries the command's inverse, so it proves itself in one press.
static uint32_t frame(uint16_t *us, uint8_t code, bool valid)
{
    uint32_t bits = 0x0000FF00u ^ (uint32_t)code << 16 ^ (uint32_t)(uint8_t)(valid ? ~code : code ^ 0x0F) << 24;
    uint32_t n = 0;
    us[n++] = 9000;
    us[n++] = 4500;
    for (int i = 0; i < 32; i++) {
        us[n++] = 560;
        us[n++] = bits >> i & 1 ? 1690 : 560;
    }
    us[n++] = 560;
    return n;
}

static void learn(Remote *r, const char *id, uint8_t code)
{
    Signal s;
    uint16_t us[SIGNAL_MAX];
    uint32_t n = frame(us, code, true);
    bool ok = signal_set(&s, us, n) && remote_set(r, id, &s, 1);
    assert(ok);
}

static void load(Library *lib)
{
    static const char *const other[] = {"x:Projector", "x:Screen down", "x:Screen up", "x:HDMI 1", "x:HDMI 2"};
    for (int k = 0; k < KIND_COUNT; k++) {
        Remote *r = calloc(1, sizeof *r);
        assert(r);
        r->kind = (Kind)k;
        r->order = (uint32_t)k;
        r->sends = 1;
        snprintf(r->file, sizeof r->file, "%08x", k + 1);
        snprintf(r->name, sizeof r->name, "%s", LAYOUTS[k].name);
        for (int i = 0; i < LAYOUTS[k].count; i++) learn(r, LAYOUTS[k].slots[i].id, (uint8_t)(k * 32 + i));
        if (k == OTHER)
            for (size_t i = 0; i < sizeof other / sizeof other[0]; i++) learn(r, other[i], (uint8_t)(k * 32 + i));
        if (k == TV) {
            bool ok = remote_link(r, KNOWN_TAG);
            assert(ok);
        }
        lib->items[lib->count++] = r;
    }
}

void submit(Job next)
{
    assert(!latency && !listening);   // one outstanding job
    job = next;
    answer = (Answer){.kind = next.kind, .ok = true, .store = {.ok = true}};
    if (next.kind == JOB_LISTEN) {
        listening = true;
        puts("listen: press 1, 2 or 3");
    } else latency = 80;
    if (next.kind == JOB_LOAD) load(next.library);
    if (next.kind == JOB_SEND) {
        const char *id = "?";
        for (int i = 0; i < next.remote->count; i++)
            for (int j = 0; j < 2; j++)
                if (&next.remote->buttons[i].signal[j] == next.signal) id = next.remote->buttons[i].id;
        printf("send %s %s x%d\n", next.remote->name, id, next.sends);
    }
    fflush(stdout);
}

bool ir_ready(void) { return true; }
bool tags_readable(void) { return true; }

void cancel_listen(void)
{
    if (!listening) return;
    listening = false;
    answer.ok = false;
    answer.cancelled = true;
    latency = 10;
}

void feel(Feel what)
{
    static const char *const names[] = {"press", "sent", "failed", "waiting", "heard", "again", "learned",
                                        "unclear", "done", "here", "idle"};
    printf("feel %s\n", names[what]);
    fflush(stdout);
}

// The S key: the next skin, at any moment.
void next_skin(void) { ui_skin((int)(skin - SKINS + 1) % SKIN_COUNT); }

// The T and Y keys: the TV's tag, and one nobody knows.
void tag_key(int known)
{
    const char *tag = known ? KNOWN_TAG : "04:11:22:33";
    if (saver.rest.glass == GLASS_OFF) return;   // tags are not looked for
    ui_tag(tag);
    saver_use(&saver, USE_TAG, rest_ms);
}

// Keys 1 to 3 stand for three different signals. The third does not check itself.
void listen_key(int number)
{
    if (!listening || number < 1 || number > 3) return;
    listening = false;
    answer.n = frame(answer.us, (uint8_t)(200 + number), number != 3);
    answer.at_ms = lv_tick_get();
    latency = 10;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *data)
{
    (void)area, (void)data;
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) {
            int dx = x < CORNER ? CORNER - x : x >= SCREEN_W - CORNER ? x - (SCREEN_W - CORNER - 1) : 0;
            int dy = y < CORNER ? CORNER - y : y >= SCREEN_H - CORNER ? y - (SCREEN_H - CORNER - 1) : 0;
            uint32_t c = dx * dx + dy * dy > CORNER * CORNER ? 0 : pixels[y][x];
            rgb[y][x][0] = c >> 16 & 255;
            rgb[y][x][1] = c >> 8 & 255;
            rgb[y][x][2] = c & 255;
        }
    changed = true;
    lv_display_flush_ready(display);
}

static void read_touch(lv_indev_t *device, lv_indev_data_t *data)
{
    (void)device;
    *data = sample;
}

// LVGL draws less, without a word, once its memory runs out: better to stop.
static void memory_left(void)
{
    lv_mem_monitor_t m;
    lv_mem_monitor(&m);
    if (m.free_biggest_size >= 64 * 1024) return;
    puts("LVGL is out of memory");
    abort();
}

void device_size(int *w, int *h) { *w = SCREEN_W, *h = SCREEN_H; }

void device_start(void)
{
    lv_init();
    lv_display_t *display = lv_display_create(SCREEN_W, SCREEN_H);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_flush_cb(display, flush);
    lv_display_set_buffers(display, pixels, NULL, sizeof pixels, LV_DISPLAY_RENDER_MODE_FULL);
    pointer = lv_indev_create();
    lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(pointer, read_touch);
    lv_indev_set_mode(pointer, LV_INDEV_MODE_EVENT);
    ui_start();
    saver_start(&saver, &PANEL, 100, rest_ms);
}

void short_times(void)
{
    rest_speed = rest_speed == 1 ? 10 : 1;
    printf("screen saving %s\n", rest_speed == 1 ? "at its own times" : "ten times as fast");
    fflush(stdout);
}

void pick_up(void) { saver_use(&saver, USE_MOVE, rest_ms); }

// A physical button: it always reaches the app.
void key(int which, int pressed) { saver_key(&saver, which, pressed, rest_ms); }

void touch(int x, int y, int pressed)
{
    if (!saver_touch(&saver, pressed, rest_ms)) return;   // it only woke the screen
    sample.point = (lv_point_t){x, y};
    sample.state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    lv_indev_read(pointer);
}

const void *tick(int ms)
{
    lv_tick_inc(ms);
    if (latency > 0 && (latency -= ms) <= 0) {
        latency = 0;
        ui_answer(&answer);
    }
    ui_tick();
    lv_timer_handler();
    memory_left();
    rest_ms += (uint32_t)ms * rest_speed;
    saver_step(&saver, ui_working(), ui_teaching(), rest_ms);
    uint8_t now = asleep ? 0 : level;
    if (now != shown) changed = true;
    shown = now;
    if (!changed) return NULL;
    changed = false;
    if (shown == 100) return rgb;
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++)
            for (int c = 0; c < 3; c++) dimmed[y][x][c] = (unsigned char)(rgb[y][x][c] * shown / 100);
    return dimmed;
}
