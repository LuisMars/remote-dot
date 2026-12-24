// SPDX-License-Identifier: GPL-3.0-or-later
// The screen, buttons and clock. The worker that does the jobs is still to be written.
#include "app.h"
#include "kode.h"
#include "kode_log.h"
#include "kscreen.h"

KODE_APP_MANIFEST("Remote Dot", "tools");

#define TAG "remote"

void submit(Job job) { (void)job; }
void cancel_listen(void) {}
void feel(Feel what) { (void)what; }

enum { RENDER = MAX_SIG, TICK };

typedef struct {
    QActive super;
    kscreen_t screen;
    QTimeEvt tick;
} App;

static App app;
static bool turned;
static QEvtPtr events[2 * KQP_AO_QUEUE_LEN];
static StackType_t stack[KQP_AO_STACK_BYTES / sizeof(StackType_t)];

// Held sideways, the infrared edge at the top. CONFIG_KSCREEN_ROTATE_PAD turns the pad with it. The app
// is laid out for that, so it does not start until the screen has turned.
static void turn(App *me)
{
    if (kscreen_set_rotation(&me->screen, LV_DISPLAY_ROTATION_270) != KODE_OK) {
        KLOG_E(TAG, "cannot turn the screen");
        return;
    }
    turned = true;
    ui_start();
}

static QState running(App *me, const QEvt *e)
{
    switch (e->sig) {
    case Q_ENTRY_SIG:
        lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);
        turn(me);
        QTimeEvt_armX(&me->tick, KQP_TICKS_PER_MS(20), 0);
        break;
    case TICK:
        if (turned) ui_tick();
        else turn(me);
        QTimeEvt_armX(&me->tick, KQP_TICKS_PER_MS(20), 0);
        break;
    case RENDER: kscreen_tick(&me->screen); break;
    case TOUCH_EVT_SIG: kscreen_touch(&me->screen, (const TouchEvt *)e); break;
    case DISPLAY_REPAINT_SIG: kscreen_repaint(&me->screen); break;
    case DISPLAY_PARK_SIG: kscreen_park(&me->screen, ((const DisplayParkEvt *)e)->seq); break;
    case POWER_CRITICAL_SIG: kscreen_critical(&me->screen, (const PowerCriticalEvt *)e); break;
    case BUTTON_EVT_SIG: {
        static const Key keys[] = {
            [KODE_SYS_BUTTON_UP] = K_UP, [KODE_SYS_BUTTON_DOWN] = K_DOWN,
            [KODE_SYS_BUTTON_LEFT] = K_LEFT, [KODE_SYS_BUTTON_RIGHT] = K_RIGHT,
            [KODE_SYS_BUTTON_TOP] = K_ACTION, [KODE_SYS_BUTTON_BOT] = K_BACK,
        };
        const ButtonEvt *button = (const ButtonEvt *)e;
        if (turned && (unsigned)button->id < Q_DIM(keys)) ui_key(keys[button->id], button->pressed);
        break;
    }
    default: return Q_SUPER(&QHsm_top);
    }
    return Q_HANDLED();
}

static QState opening(App *me, const QEvt *e)
{
    if (e->sig == DISPLAY_STATE_SIG && kscreen_open(&me->screen, (const DisplayStateEvt *)e) == KODE_OK)
        return Q_TRAN(&running);
    return Q_SUPER(&QHsm_top);
}

static QState initial(App *me, const void *par)
{
    (void)par;
    QActive_subscribe(&me->super, BUTTON_EVT_SIG);
    kscreen_start(&me->screen);
    return Q_TRAN(&opening);
}

void app_main(void)
{
    kode_init();
    QActive_ctor(&app.super, Q_STATE_CAST(&initial));
    kscreen_ctor(&app.screen, &app.super, (enum_t)RENDER);
    QTimeEvt_ctorX(&app.tick, &app.super, (enum_t)TICK, 0U);
    QActive_setAttr(&app.super, TASK_NAME_ATTR, "remote");
    QACTIVE_START(&app.super, KODE_PRIO_USER_GUI, events, Q_DIM(events), stack, sizeof stack, NULL);
}
