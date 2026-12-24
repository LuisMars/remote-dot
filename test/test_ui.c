// SPDX-License-Identifier: GPL-3.0-or-later
// The real UI on a native LVGL display. submit() records the job and the test supplies answers.
#include "app.h"
#include "lvgl.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t pixels[SCREEN_H][SCREEN_W];
static lv_indev_t *pointer;
static lv_indev_data_t sample;
static Job last;
static int jobs, listen_cancels, feels[FEEL_IDLE + 1];

void submit(Job job) { last = job; jobs++; }
void cancel_listen(void) { listen_cancels++; }
void feel(Feel what) { feels[what]++; }

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *data)
{
    (void)area, (void)data;
    lv_display_flush_ready(display);
}

static void read_touch(lv_indev_t *device, lv_indev_data_t *data)
{
    (void)device;
    *data = sample;
}

static void run(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 10) {
        lv_tick_inc(10);
        ui_tick();
        lv_timer_handler();
    }
}

static void touch(int x, int y, bool pressed)
{
    sample.point = (lv_point_t){x, y};
    sample.state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    lv_indev_read(pointer);
    run(10);
}

// A screenshot with the glass's rounded corners masked in grey.
static void capture(const char *dir, const char *name)
{
    char path[256];
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    FILE *f = fopen(path, "wb");
    assert(f);
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) {
            int dx = x < CORNER ? CORNER - x : x >= SCREEN_W - CORNER ? x - (SCREEN_W - CORNER - 1) : 0;
            int dy = y < CORNER ? CORNER - y : y >= SCREEN_H - CORNER ? y - (SCREEN_H - CORNER - 1) : 0;
            uint32_t c = dx * dx + dy * dy > CORNER * CORNER ? 0x3c3c42 : pixels[y][x];
            fputc(c >> 16 & 255, f), fputc(c >> 8 & 255, f), fputc(c & 255, f);
        }
    assert(!fclose(f));
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "build-sim";
    lv_init();
    lv_display_t *display = lv_display_create(SCREEN_W, SCREEN_H);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(display, pixels, NULL, sizeof pixels, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(display, flush);
    pointer = lv_indev_create();
    lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(pointer, read_touch);
    lv_indev_set_mode(pointer, LV_INDEV_MODE_EVENT);

    ui_start();
    run(50);
    assert(jobs == 1 && last.kind == JOB_LOAD && last.library && !last.library->count);
    Answer loaded = {.kind = JOB_LOAD, .ok = true, .store = {.ok = true}};
    ui_answer(&loaded);
    touch(SCREEN_W / 2, SCREEN_H / 2, true);
    touch(SCREEN_W / 2, SCREEN_H / 2, false);
    capture(dir, "blank");
    assert(jobs == 1 && !listen_cancels && !feels[FEEL_PRESS]);

    puts("UI tests passed");
    lv_deinit();
    return 0;
}
