// SPDX-License-Identifier: GPL-3.0-or-later
// The screen, buttons, clock and feedback in one Active Object; the slow jobs in app_main's task.
#include "app.h"
#include "chime.h"
#include "rest.h"
#include "skin.h"
#include "esp_heap_caps.h"
#include "kode.h"
#include "kode_log.h"
#include "kode_sys.h"
#include "kscreen.h"
#include "kdrv_radio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

KODE_APP_MANIFEST("Remote Dot", "tools");

#define TAG "remote"

#define WINDOW_MS   1000     // a cancel is noticed between two of these; a receive cannot be ended early
#define LINK_MS     15000    // how long the link to the infrared hardware may take to come up
#define KICK_MS     100
#define CARRIER_HZ  38000
#define SEND_GAP_MS 25       // silence between copies
#define REPEAT_MS   110      // the least time from one send to the next, so that holds are paced
#define MOTION_MS   100      // ten samples a second: enough to time the half second of lying face down
// A look for a tag keeps the reader's field up for NFC_WINDOW_MS, then it rests: about one look every 1.2 s,
// which is soon enough for a tag held to the Dot and leaves the field off five sixths of the time.
#define NFC_WINDOW_MS 200
#define NFC_REST_MS   1000
// With the screen off, only for a linked tag to wake it: half the window, and about every 2 s.
#define NFC_DARK_WINDOW_MS 100
#define NFC_DARK_REST_MS   1900
#define MOTION_DARK_MS 200   // five samples a second still catch a hand picking it up
#define ASK_AGAIN_MS   500   // a refused sleep or wake is asked again after this
#define STACK_BYTES (12 * 1024)   // LVGL draws here, and learner_feed takes 1 KB

static QueueHandle_t jobs, answers;
static atomic_bool cancelled;
static bool listening;   // the receiver is at work, in the Active Object's view

void submit(Job job)
{
    // cleared here, not by the worker, so that a cancel made before the listen starts still counts
    if (job.kind == JOB_LISTEN) atomic_store(&cancelled, false), listening = true;
    BaseType_t sent = xQueueSend(jobs, &job, 0);
    configASSERT(sent == pdTRUE);   // one job outstanding
}

void cancel_listen(void) { atomic_store(&cancelled, true); }

// Infrared is behind the link to the C5. Until it is up, reads are empty just as a quiet window is.
bool ir_ready(void) { return kdrv_radio_link_up(); }

// ---- feedback, all in the Active Object ----

typedef struct {
    uint16_t seg[5];     // vibration: on, off, on... ms
    uint8_t n, gain;
    uint16_t note[5];    // Hz, ended by 0
    uint8_t r, g, b;
    uint16_t led_ms;     // 0: the LED stays
} Cue;

#define BLUE  0, 60, 255
#define GREEN 0, 255, 60
#define AMBER 255, 90, 0
// Very light: one short touch for almost everything. Raise GENTLE if it cannot be felt.
#define GENTLE 18
#define TOUCH_1 {6}, 1, GENTLE
#define TOUCH_2 {8, 70, 8}, 3, GENTLE + 8

static const Cue CUES[] = {
    [FEEL_PRESS]   = {TOUCH_1},
    [FEEL_SENT]    = {{0}, 0, 0, {0}, BLUE, 150},   // the press has ticked already
    [FEEL_FAILED]  = {TOUCH_2, {988, 784}, AMBER, 2500},
    [FEEL_WAITING] = {{0}, 0, 0, {0}, BLUE, 0},
    [FEEL_HEARD]   = {TOUCH_1, {1047, 1568}, GREEN, 600},
    [FEEL_AGAIN]   = {TOUCH_1, {1047}, BLUE, 0},
    [FEEL_LEARNED] = {TOUCH_1, {1047, 1319, 1568}, GREEN, 800},
    [FEEL_UNCLEAR] = {TOUCH_2, {784}, AMBER, 1500},
    [FEEL_DONE]    = {TOUCH_1, {1047, 1319, 1047, 1568}, GREEN, 1200},
    [FEEL_HERE]    = {TOUCH_1, {0}, GREEN, 600},
};

static struct {
    uint32_t led_at, led_ms;
    bool fade, off_due;   // off_due: the LED would not go out yet
    bool sounding;        // the speaker is still reading chime
    const uint16_t *next; // the newest cue that came meanwhile, or NULL
} cue;

static QActive *ear;     // told when a sound has ended
static int16_t *chime;   // one cue's sound, lent to the speaker while it plays

static void led_off(void) { cue.off_due = kode_sys_led_set_rgb(0, 0, 0) != KODE_OK; }

// Every tick: the end (or fade) of a flash.
static void cue_step(void)
{
    uint32_t now = lv_tick_get();
    if (cue.off_due) led_off();
    if (!cue.led_ms) return;
    uint32_t gone = now - cue.led_at;
    if (gone >= cue.led_ms) {
        cue.led_ms = 0;
        led_off();
    } else if (cue.fade) {
        uint32_t left = cue.led_ms - gone;
        const Cue *c = &CUES[FEEL_DONE];
        kode_sys_led_set_rgb(c->r * left / cue.led_ms, c->g * left / cue.led_ms, c->b * left / cue.led_ms);
    }
}

// The buffer is not touched while the speaker reads it: a cue that comes meanwhile waits, and the newest wins.
static void sound(const uint16_t *notes)
{
    if (!notes[0]) return;
    if (cue.sounding) {
        cue.next = notes;
        return;
    }
    if (!chime) chime = heap_caps_malloc(CHIME_MAX * sizeof *chime, MALLOC_CAP_SPIRAM);
    if (chime) cue.sounding = kode_sys_audio_play(ear, chime, chime_render(notes, chime)) == KODE_OK;
}

static void sound_ended(void)
{
    const uint16_t *notes = cue.next;
    cue.sounding = false;
    cue.next = NULL;
    if (notes) sound(notes);
}

void feel(Feel what)
{
    if (what == FEEL_IDLE) {
        cue.led_ms = 0;
        led_off();
        return;
    }
    const Cue *c = &CUES[what];
    if (c->n) kode_sys_haptic_play_pattern(c->seg, c->n, c->gain);   // refused when the motor is busy
    if (what == FEEL_PRESS) return;   // a tick only: the LED and its timer stay as they are
    cue.off_due = false;
    kode_sys_led_set_rgb(c->r, c->g, c->b);
    cue.led_at = lv_tick_get();
    cue.led_ms = c->led_ms;
    cue.fade = what == FEEL_DONE;
    cue_step();
    sound(c->note);
}

// ---- the worker ----

// Made by idf.py -DREMOTE_DOT_PREVIEW=1: sample remotes, and nothing is sent or stored.
#if REMOTE_DOT_PREVIEW
static void add_sample(Library *lib, Kind kind, const Signal *signal)
{
    Remote *r = calloc(1, sizeof *r);
    if (!r) return;
    r->kind = kind;
    r->order = (uint32_t)lib->count;
    r->sends = 1;
    snprintf(r->file, sizeof r->file, "%08x", (unsigned)lib->count);
    snprintf(r->name, sizeof r->name, "%s", LAYOUTS[kind].name);
    for (int i = 0; i < LAYOUTS[kind].count; i++) remote_set(r, LAYOUTS[kind].slots[i].id, signal, 1);
    if (kind == TV) {
        remote_set(r, "x:Netflix", signal, 1);
        remote_set(r, "x:Subtitles", signal, 1);
    }
    lib->items[lib->count++] = r;
}

static bool preview(const Job *job, Answer *a)
{
    if (job->kind == JOB_LISTEN) return false;
    if (job->kind == JOB_LOAD) {
        static Signal s = {.n = 67, .us = {9000, 4500}};
        for (int i = 2; i < s.n; i++) s.us[i] = i % 4 == 3 ? 1690 : 560;
        for (Kind k = TV; k <= LIGHTS; k++) add_sample(job->library, k, &s);
    } else if (job->kind == JOB_SEND) {
        uint32_t ms = signal_length_us(job->signal) / 1000 + 1 + SEND_GAP_MS;
        kode_delay((job->sends - 1) * ms + (ms > REPEAT_MS ? ms : REPEAT_MS));
    }
    a->ok = a->store.ok = true;
    return true;
}
#else
#define preview(job, answer) false
#endif

static bool send(const Signal *signal, int sends)
{
    static uint16_t us[SIGNAL_MAX];
    uint32_t n = signal->n;
    memcpy(us, signal->us, n * sizeof us[0]);
    // without a space of its own the hardware ends the frame with a longer one
    if (n % 2 && n < SIGNAL_MAX) us[n++] = SEND_GAP_MS * 1000;
    // kode_ir_send_raw returns once the frame is queued, so the frame and its gap are waited out here
    uint32_t ms = signal_length_us(signal) / 1000 + 1 + SEND_GAP_MS;
    for (int i = 0; i < sends; i++) {
        if (i) kode_delay(ms);
        if (!kode_ir_send_raw(us, n, CARRIER_HZ)) {
            KLOG_E(TAG, "send: %s", kode_error());
            return false;
        }
    }
    kode_delay(ms > REPEAT_MS ? ms : REPEAT_MS);
    return true;
}

// Windows follow one another at once: a press between two would be lost.
static void listen(Answer *a)
{
    // a read asks for the link and gives up after its own time, so ask until it is there
    for (uint32_t start = kode_uptime_ms(); !ir_ready(); kode_delay(KICK_MS)) {
        if (atomic_load(&cancelled)) return;
        if (kode_uptime_ms() - start >= LINK_MS) {
            KLOG_E(TAG, "the infrared link did not come up");
            return;
        }
        kode_ir_receive_raw(KICK_MS);
    }
    while (!atomic_load(&cancelled)) {
        const kode_ir_raw_t *raw = kode_ir_receive_raw(WINDOW_MS);
        if (raw->count) {
            a->n = raw->count < SIGNAL_MAX ? raw->count : SIGNAL_MAX;
            memcpy(a->us, raw->us, a->n * sizeof a->us[0]);
            a->at_ms = kode_uptime_ms();
            a->ok = true;
            return;
        }
        // read the error before any other kode.h call, which would clear it
        if (strncmp(kode_error(), "no infrared signal", 18)) {
            KLOG_E(TAG, "receive: %s", kode_error());
            return;
        }
    }
}

static void work(const Job *job, Answer *a)
{
    memset(a, 0, sizeof *a);
    a->kind = job->kind;
    if (preview(job, a)) return;
    switch (job->kind) {
    case JOB_LOAD:
        a->store = store_load(job->library);
        break;
    case JOB_LISTEN: listen(a); return;
    case JOB_SEND: a->ok = send(job->signal, job->sends); return;
    case JOB_SAVE:
        if (!job->remote->file[0]) store_new_file(job->remote->file);
        a->store = store_save(job->remote);
        break;
    case JOB_SYNC: a->store = store_sync(job->library); break;
    case JOB_RESTORE: a->store = store_restore(job->library); break;
    case JOB_DELETE: a->store = store_delete(job->remote); break;
    case JOB_SETTING: {
        char value[8];
        snprintf(value, sizeof value, "%d", job->skin);
        a->ok = kode_setting_set("skin", value);
        if (!a->ok) KLOG_E(TAG, "skin: %s", kode_error());
        return;
    }
    }
    a->ok = a->store.ok;
}

// The Active Object's end of the answer queue.
static void take_answer(void)
{
    static Answer a;   // over 1 KB
    if (xQueueReceive(answers, &a, 0) != pdTRUE) return;
    // a cancel wins, even one that came after the worker had heard or answered
    if (a.kind == JOB_LISTEN) listening = false;
    if (a.kind == JOB_LISTEN && atomic_load(&cancelled)) a.ok = false, a.cancelled = true;
    ui_answer(&a);
}

enum { RENDER = MAX_SIG, TICK };

typedef struct {
    QActive super;
    kscreen_t screen;
    QTimeEvt tick;
} App;

static App app;
static bool turned;
static QEvtPtr events[2 * KQP_AO_QUEUE_LEN];
static StackType_t stack[STACK_BYTES / sizeof(StackType_t)];

// Held sideways, the infrared edge at the top. CONFIG_KSCREEN_ROTATE_PAD turns the pad with it. The app
// is laid out for that, so it does not start until the screen has turned.
// ---- saving the screen ----

// rest.c says what the screen should be; this asks AO_Display for it. The app runs on with the glass off.
static struct {
    Rest rest;
    uint8_t bright, pct;   // the brightness set in KodeOS, which is full; and what the glass was last asked for
    bool off;              // what AO_Display was last asked for: asleep or awake
    uint32_t retry_at;     // after a refusal; 0 when none
    bool finger;           // a finger is down
    uint8_t keys;          // the buttons held, a bit each
} saver;

static void glass_apply(void)
{
    if (saver.retry_at && (int32_t)(lv_tick_get() - saver.retry_at) < 0) return;
    saver.retry_at = 0;
    bool off = saver.rest.glass == GLASS_OFF;
    if (off != saver.off) {
        if (kode_sys_screen_sleep(off) != KODE_OK) return;   // again at the next tick
        saver.off = off;
        if (off) feel(FEEL_IDLE);
    }
    int dim = saver.bright / DIM_SHARE;
    if (dim < (int)KODE_SYS_SCREEN_BRIGHT_MIN) dim = KODE_SYS_SCREEN_BRIGHT_MIN;
    uint8_t pct = saver.rest.glass == GLASS_FULL ? saver.bright : (uint8_t)dim;
    // Asked right behind a wake, so that the glass lights once, at this level. Never stored.
    if (!off && pct != saver.pct && kode_sys_screen_brightness(pct) == KODE_OK) saver.pct = pct;
}

// The Dot was used. false: a touch that only wakes the screen.
static bool used(Use use)
{
    bool forward = rest_use(&saver.rest, use, lv_tick_get());
    saver.retry_at = 0;   // no waiting to wake
    glass_apply();        // at once, not at the next tick
    return forward;
}

// Whether the UI gets this touch: not one that landed on a dark screen, until that finger has lifted.
static bool touch_passes(const TouchEvt *t)
{
    if (t->pressed) {
        saver.finger = true;
        return used(USE_TOUCH);
    }
    if (!saver.finger) return true;
    saver.finger = false;
    return rest_lift(&saver.rest, lv_tick_get());
}

static void sleep_answered(const DisplaySleepEvt *a)
{
    // WOKEN: a sleep that our own wake overtook
    if (a->who != DISPLAY_SLEEP_WHO_APP || a->rc == KODE_OK || a->why == DISPLAY_SLEEP_WHY_WOKEN) return;
    saver.off = !saver.off;   // it did not happen; every request can safely be made again
    saver.retry_at = (lv_tick_get() + ASK_AGAIN_MS) | 1;
}

static void glass_step(void)
{
    rest_step(&saver.rest, ui_working() || saver.finger || saver.keys, ui_teaching(), lv_tick_get());
    glass_apply();
}

static bool left_alone(void) { return lv_tick_get() - saver.rest.used_ms >= SLEEP_AFTER_MS; }

// ---- motion ----

// Read while a face down Dot would mean something, and while a dimmed or dark one waits to be picked up.
static struct {
    MotionState motion;
    bool parked;      // the renderer is stopped
    bool asked;       // a sample is on its way
    uint32_t at;      // of the last request
} sense;

static bool dark(void) { return sense.parked || saver.rest.glass == GLASS_OFF; }

static bool sensing(void)
{
    if (ui_muted()) return true;   // turned back, it unmutes, however long that takes
    if (saver.rest.glass != GLASS_FULL && !left_alone()) return true;
    return !dark() && ui_wants_motion();
}

static void sense_step(App *me)
{
    if (!sensing()) {
        sense.motion = (MotionState){0};   // what comes later starts afresh
    } else if (!sense.asked && lv_tick_elaps(sense.at) >= (dark() ? MOTION_DARK_MS : MOTION_MS)) {
        sense.at = lv_tick_get();
        sense.asked = kode_sys_imu_read(&me->super) == KODE_OK;
    }
}

static void sample(const kode_sys_imu_answer_t *a)
{
    sense.asked = false;
    if (a->rc != KODE_OK || !sensing()) return;   // one failed read is nothing
    // the chip's axes are the board's: z is out of the glass
    Motion what = motion_feed(&sense.motion, a->sample.a_mg[0] / 1000.0f, a->sample.a_mg[1] / 1000.0f,
                              a->sample.a_mg[2] / 1000.0f, lv_tick_get());
    if (what == MOTION_PICKED_UP) used(USE_MOVE);
    else if (what) ui_motion(what);
}

// ---- tags ----

#if REMOTE_DOT_NFC
#if !CONFIG_KODEOS_NFC
#error "the NFC reader is not configured: delete sdkconfig and build again"
#endif

static struct {
    TagSeen seen;
    bool asked, none;   // a look is under way; no reader is fitted
    uint32_t at;        // when the last look ended
} nfc;

// The answer to one look. Only the tag's ID is read; nothing is written to it.
static void nfc_answer(const kode_sys_nfc_read_answer_t *a)
{
    nfc.asked = false;
    nfc.at = lv_tick_get();
    if (a->rc == KODE_IO_ERROR) nfc.none = true;
    if (a->rc != KODE_OK && a->rc != KODE_TIMEOUT) return;   // the reader was busy: nothing was seen either way
    char id[TAG_MAX] = "";
    if (a->rc == KODE_OK && a->tag.uid_len * 3 <= TAG_MAX)
        for (int i = 0; i < a->tag.uid_len; i++)
            snprintf(id + 3 * i, sizeof id - 3 * (size_t)i, "%02X:", a->tag.uid[i]);
    if (*id) id[strlen(id) - 1] = 0;
    // on a dark screen only a linked tag does anything
    if (tag_look(&nfc.seen, id, nfc.at) && (saver.rest.glass != GLASS_OFF || ui_knows_tag(id))) {
        ui_tag(id);
        used(USE_TAG);
    }
}

// Not while the receiver listens; and on a dark screen only for a tag that would wake it, and not for ever.
static void nfc_step(App *me)
{
    bool off = dark();
    if (nfc.none || nfc.asked || listening || lv_tick_elaps(nfc.at) < (off ? NFC_DARK_REST_MS : NFC_REST_MS)) return;
    if (off && (!ui_has_tags() || left_alone())) return;
    nfc.asked = kode_sys_nfc_read_tag(&me->super, off ? NFC_DARK_WINDOW_MS : NFC_WINDOW_MS) == KODE_OK;
}
#endif

static void turn(App *me)
{
    if (kscreen_set_rotation(&me->screen, LV_DISPLAY_ROTATION_270) != KODE_OK) {
        KLOG_E(TAG, "cannot turn the screen");
        return;
    }
    turned = true;
    saver.rest = (Rest){.used_ms = lv_tick_get()};
    ui_start();
}

static QState running(App *me, const QEvt *e)
{
    switch (e->sig) {
    case Q_ENTRY_SIG:
        lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(skin->bg), 0);
        turn(me);
        QTimeEvt_armX(&me->tick, KQP_TICKS_PER_MS(20), 0);
        break;
    case TICK:
        if (turned) {
            take_answer();
            cue_step();
            ui_tick();
            glass_step();
            sense_step(me);
#if REMOTE_DOT_NFC
            nfc_step(me);
#endif
        } else {
            turn(me);
        }
        QTimeEvt_armX(&me->tick, KQP_TICKS_PER_MS(20), 0);
        break;
    case AUDIO_DONE_SIG: sound_ended(); break;
    case RENDER: kscreen_tick(&me->screen); break;
    case TOUCH_EVT_SIG:
        if (touch_passes((const TouchEvt *)e)) kscreen_touch(&me->screen, (const TouchEvt *)e);
        break;
    case DISPLAY_REPAINT_SIG:
        sense.parked = false;
        kscreen_repaint(&me->screen);
        break;
    case DISPLAY_PARK_SIG:
        sense.parked = true;
        kscreen_park(&me->screen, ((const DisplayParkEvt *)e)->seq);
        break;
    case DISPLAY_SLEEP_SIG: sleep_answered((const DisplaySleepEvt *)e); break;
    case IMU_SAMPLE_RSP_SIG: sample((const kode_sys_imu_answer_t *)e); break;
#if REMOTE_DOT_NFC
    case NFC_READ_RSP_SIG: nfc_answer((const kode_sys_nfc_read_answer_t *)e); break;
#endif
    case POWER_CRITICAL_SIG:
        used(USE_MOVE);   // the warning is to be seen
        kscreen_critical(&me->screen, (const PowerCriticalEvt *)e);
        break;
    case BUTTON_EVT_SIG: {
        static const Key keys[] = {
            [KODE_SYS_BUTTON_UP] = K_UP, [KODE_SYS_BUTTON_DOWN] = K_DOWN,
            [KODE_SYS_BUTTON_LEFT] = K_LEFT, [KODE_SYS_BUTTON_RIGHT] = K_RIGHT,
            [KODE_SYS_BUTTON_TOP] = K_ACTION, [KODE_SYS_BUTTON_BOT] = K_BACK,
        };
        const ButtonEvt *button = (const ButtonEvt *)e;
        if (turned && (unsigned)button->id < Q_DIM(keys)) {
            // the UI first: a press is never held back by the screen
            ui_key(keys[button->id], button->pressed);
            if (button->pressed) {
                saver.keys |= (uint8_t)(1u << button->id);
                used(USE_KEY);
            } else saver.keys &= (uint8_t)~(1u << button->id);
        }
        break;
    }
    default: return Q_SUPER(&QHsm_top);
    }
    return Q_HANDLED();
}

static QState opening(App *me, const QEvt *e)
{
    if (e->sig == DISPLAY_STATE_SIG && kscreen_open(&me->screen, (const DisplayStateEvt *)e) == KODE_OK) {
        // the level set in KodeOS, read before anything here has changed it
        uint8_t bright = ((const DisplayStateEvt *)e)->bright;
        saver.bright = saver.pct = bright >= KODE_SYS_SCREEN_BRIGHT_MIN ? bright : KODE_SYS_SCREEN_BRIGHT_MAX;
        return Q_TRAN(&running);
    }
    return Q_SUPER(&QHsm_top);
}

static QState initial(App *me, const void *par)
{
    (void)par;
    ear = &me->super;
    QActive_subscribe(&me->super, BUTTON_EVT_SIG);
    QActive_subscribe(&me->super, DISPLAY_SLEEP_SIG);
    kscreen_start(&me->screen);
    return Q_TRAN(&opening);
}

void app_main(void)
{
    kode_init();
    jobs = xQueueCreate(1, sizeof(Job));
    answers = xQueueCreate(1, sizeof(Answer));
    configASSERT(jobs && answers);
    // before anything is drawn, so that it does not flash in another skin; nothing kept is the first
    skin_use(atoi(kode_setting_get("skin")));
    QActive_ctor(&app.super, Q_STATE_CAST(&initial));
    kscreen_ctor(&app.screen, &app.super, (enum_t)RENDER);
    QTimeEvt_ctorX(&app.tick, &app.super, (enum_t)TICK, 0U);
    QActive_setAttr(&app.super, TASK_NAME_ATTR, "remote");
    QACTIVE_START(&app.super, KODE_PRIO_USER_GUI, events, Q_DIM(events), stack, sizeof stack, NULL);
    for (;;) {
        static Answer answer;
        Job job;
        if (xQueueReceive(jobs, &job, portMAX_DELAY) != pdTRUE) continue;
        work(&job, &answer);
        xQueueSend(answers, &answer, portMAX_DELAY);
        // ask for the link early, but after the answer: the remotes show without it
        if (job.kind == JOB_LOAD) kode_ir_receive_raw(KICK_MS);
    }
}
