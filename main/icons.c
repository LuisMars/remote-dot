// SPDX-License-Identifier: GPL-3.0-or-later
#include "icons.h"
#include "skin.h"
#include "icon_masks.h"
#include <string.h>
#include <strings.h>

typedef struct { const char *key; const lv_image_dsc_t *icon; } Named;

// Everyone knows these: a key shows the icon and no word.
static const Named ALONE[] = {
    {"power", &power_48},     {"mute", &mute_48},       {"home", &home_48},     {"play", &play_pause_48},
    {"pause", &pause_48},     {"rewind", &rewind_48},   {"forward", &forward_48},
    {"up", &up_48},           {"down", &down_48},       {"left", &left_48},     {"right", &right_48},
    {"timer", &timer_48},
};

// The small sign between a rocker's + and -. Channel and bass say their word there.
static const Named SIGNS[] = {
    {"vol_up", &speaker_40},      {"vol_down", &speaker_40},  {"speed_up", &fan_sign_40},
    {"speed_down", &fan_sign_40}, {"brighter", &sun_40},      {"dimmer", &sun_40},
};

// Whole names that say what a button does as well as an icon can. Any other name stays a word.
static const Named NAMES[] = {
    {"power", &power_48},         {"mute", &mute_48},           {"home", &home_48},       {"play", &play_48},
    {"pause", &pause_48},         {"play/pause", &play_pause_48}, {"rewind", &rewind_48},
    {"fast forward", &forward_48}, {"stop", &stop_48},          {"next", &next_48},       {"previous", &previous_48},
    {"record", &record_48},       {"eject", &eject_48},         {"search", &search_48},   {"settings", &settings_48},
    {"info", &info_48},           {"subtitles", &subtitles_48}, {"cc", &subtitles_48},    {"timer", &timer_48},
    {"volume up", &speaker_40},   {"volume down", &speaker_40},
};

#define FIND(table, key) find(table, sizeof table / sizeof table[0], key, strlen(key))

static const lv_image_dsc_t *find(const Named *table, size_t n, const char *key, size_t length)
{
    for (size_t i = 0; i < n; i++)
        if (strlen(table[i].key) == length && !strncasecmp(table[i].key, key, length)) return table[i].icon;
    return NULL;
}

// The name without the spaces around it.
static const char *trimmed(const char *name, size_t *length)
{
    while (*name == ' ') name++;
    size_t n = strlen(name);
    while (n && name[n - 1] == ' ') n--;
    *length = n;
    return name;
}

const lv_image_dsc_t *icon_for(const char *id, const char *label, bool *alone)
{
    *alone = false;
    if (strncmp(id, "x:", 2)) {
        const lv_image_dsc_t *found = FIND(ALONE, id);
        *alone = found != NULL;
        return found ? found : FIND(SIGNS, id);
    }
    size_t n;
    const char *name = trimmed(label, &n);
    const lv_image_dsc_t *found = find(NAMES, sizeof NAMES / sizeof NAMES[0], name, n);
    *alone = found != NULL;
    return found;
}

int icon_sign(const char *name)
{
    size_t n;
    name = trimmed(name, &n);
    if (n == 9 && !strncasecmp(name, "volume up", n)) return 1;
    return n == 11 && !strncasecmp(name, "volume down", n) ? -1 : 0;
}

Dot icon_dot(const char *name)
{
    static const char *const colours[] = {[DOT_RED] = "red", [DOT_GREEN] = "green", [DOT_YELLOW] = "yellow",
                                          [DOT_BLUE] = "blue"};
    size_t n;
    name = trimmed(name, &n);
    for (int i = DOT_RED; i <= DOT_BLUE; i++)
        if (strlen(colours[i]) == n && !strncasecmp(colours[i], name, n)) return (Dot)i;
    return DOT_NONE;
}

const lv_image_dsc_t *kind_icon(Kind kind, bool large)
{
    static const lv_image_dsc_t *const icons[KIND_COUNT][2] = {
        [TV] = {&tv_64, &tv_96},         [SOUNDBAR] = {&soundbar_64, &soundbar_96}, [FAN] = {&fan_64, &fan_96},
        [LIGHTS] = {&bulb_64, &bulb_96}, [OTHER] = {&other_64, &other_96},
    };
    return icons[kind][large];
}

const lv_image_dsc_t *icon(Icon which)
{
    static const lv_image_dsc_t *const icons[ICON_COUNT] = {
        [ICON_PLUS] = &plus_48,
        [ICON_PLUS_SIGN] = &plus_sign_44,   [ICON_MINUS_SIGN] = &minus_sign_44,
        [ICON_BACK] = &chevron_30,          [ICON_PALETTE] = &palette_40,
        [ICON_CHECK] = &check_30,           [ICON_MORE] = &more_48,
        [ICON_TAG_LARGE] = &tag_96,         [ICON_BACKSPACE] = &backspace_40,
        [ICON_UP] = &up_32,                 [ICON_DOWN] = &down_32,
        [ICON_LEFT] = &left_32,             [ICON_RIGHT] = &right_32,
    };
    return icons[which];
}

lv_obj_t *icon_on(lv_obj_t *parent, const lv_image_dsc_t *source)
{
    lv_obj_t *o = lv_image_create(parent);
    lv_image_set_src(o, source);
    lv_obj_set_style_image_recolor_opa(o, LV_OPA_COVER, 0);
    lv_obj_t *from = parent;
    lv_style_value_t v;
    while (from && lv_obj_get_local_style_prop(from, LV_STYLE_TEXT_COLOR, &v, 0) != LV_STYLE_RES_FOUND)
        from = lv_obj_get_parent(from);
    if (!from) {
        lv_obj_set_style_image_recolor(o, lv_color_hex(skin->text), 0);
        return o;
    }
    static const lv_state_t states[] = {LV_STATE_DEFAULT, LV_STATE_CHECKED, LV_STATE_PRESSED};
    for (size_t i = 0; i < sizeof states / sizeof states[0]; i++)
        if (lv_obj_get_local_style_prop(from, LV_STYLE_TEXT_COLOR, &v, states[i]) == LV_STYLE_RES_FOUND)
            lv_obj_set_style_image_recolor(o, v.color, states[i]);
    return o;
}
