// SPDX-License-Identifier: GPL-3.0-or-later
#include "icons.h"
#include "skin.h"
#include "icon_masks.h"
#include <ctype.h>
#include <string.h>
#include <strings.h>

typedef struct { const char *key; const lv_image_dsc_t *icon; } Named;

// Everyone knows these: they stand alone.
static const Named ALONE[] = {
    {"power", &power_48},     {"mute", &mute_48},       {"home", &home_48},     {"play", &play_pause_48},
    {"pause", &pause_48},     {"rewind", &rewind_48},   {"forward", &forward_48},
    {"up", &up_48},           {"down", &down_48},       {"left", &left_48},     {"right", &right_48},
    {"back", &back_48},
};

// And these help, above their word.
static const Named SLOTS[] = {
    {"input", &input_40},         {"menu", &menu_40},           {"ok", &ok_40},
    {"vol_up", &volume_32},       {"vol_down", &volume_32},     {"ch_up", &ch_32},          {"ch_down", &ch_32},
    {"bass_up", &bass_32},        {"bass_down", &bass_32},      {"speed_up", &speed_32},    {"speed_down", &speed_32},
    {"speed_1", &speed1_40},      {"speed_2", &speed2_40},      {"speed_3", &speed3_40},
    {"swing", &swing_40},         {"timer", &timer_40},         {"on", &on_40},             {"off", &off_40},
    {"brighter", &sun_32},        {"dimmer", &sun_32},          {"warmer", &flame_40},      {"cooler", &snow_40},
};

// Names people give their own buttons, whatever the case. No brands.
static const Named NAMES[] = {
    {"subtitles", &subtitles_40}, {"cc", &subtitles_40},       {"guide", &guide_40},       {"info", &info_40},
    {"settings", &settings_40},   {"sleep", &sleep_40},        {"search", &search_40},     {"record", &record_40},
    {"stop", &stop_40},           {"next", &next_40},          {"previous", &previous_40}, {"eject", &eject_40},
    {"red", &dot_40},             {"green", &dot_40},          {"yellow", &dot_40},        {"blue", &dot_40},
    {"bluetooth", &bluetooth_40}, {"usb", &usb_40},            {"hdmi", &hdmi_40},         {"picture", &picture_40},
    {"sound", &sound_40},         {"eco", &eco_40},            {"heat", &flame_40},        {"cool", &snow_40},
    {"dry", &dry_40},             {"night", &night_40},        {"timer", &timer_40},       {"lock", &lock_40},
    // and the words the layouts use, for a remote of one's own
    {"power", &power_40},         {"mute", &mute_40},          {"home", &home_40},         {"back", &back_40},
    {"input", &input_40},         {"menu", &menu_40},          {"play", &play_40},         {"pause", &pause_40},
    {"play/pause", &play_pause_40}, {"rewind", &rewind_40},    {"fast forward", &forward_40},
    {"swing", &swing_40},         {"on", &on_40},              {"off", &off_40},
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
        return found ? found : FIND(SLOTS, id);
    }
    size_t n;
    const char *name = trimmed(label, &n);
    size_t number = n;   // "HDMI 2" is HDMI still
    while (number && isdigit((unsigned char)name[number - 1])) number--;
    while (number && name[number - 1] == ' ') number--;
    if (number == 4 && !strncasecmp(name, "hdmi", 4)) n = number;
    return find(NAMES, sizeof NAMES / sizeof NAMES[0], name, n);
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
        [TV] = {&tv_64, &tv_96},       [SOUNDBAR] = {&soundbar_64, &soundbar_96}, [FAN] = {&fan_64, &fan_96},
        [LIGHTS] = {&bulb_64, &bulb_96}, [OTHER] = {&other_64, &other_96},
    };
    return icons[kind][large];
}

const lv_image_dsc_t *icon(Icon which)
{
    static const lv_image_dsc_t *const icons[ICON_COUNT] = {
        [ICON_PLUS] = &plus_48,             [ICON_ADD] = &plus_40,
        [ICON_PLUS_SIGN] = &plus_big_48,    [ICON_MINUS_SIGN] = &minus_big_48,
        [ICON_MINUS_SMALL] = &minus_small_32,
        [ICON_BACK] = &chevron_30,          [ICON_UP] = &up_48,
        [ICON_EDIT] = &pencil_40,           [ICON_RENAME] = &keyboard_40,
        [ICON_LIST] = &list_40,             [ICON_SD] = &sd_40,
        [ICON_TRASH] = &trash_40,           [ICON_PALETTE] = &palette_40,
        [ICON_CHECK] = &check_30,          [ICON_MORE] = &more_40,
        [ICON_TAG] = &tag_40,               [ICON_TAG_LARGE] = &tag_96,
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
