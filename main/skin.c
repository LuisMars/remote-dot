// SPDX-License-Identifier: GPL-3.0-or-later
// The themes of Dot Browser. A quiet key is 60 % of the way from the glass to a key (70 % on a light glass,
// where less could not be seen), with a few light tones deeper than the browser's; the second choice of a
// question is the glass with red mixed in.
#include "skin.h"

// The same in every theme: they stand for the two physical buttons.
#define MARKS .blue = 0x0272A1, .red = 0xC9303D, .mark_text = 0xFFFFFF

const Skin SKINS[SKIN_COUNT] = {
    {MARKS, .name = "Black",
     .bg = 0x000000, .key = 0x262626, .quiet = 0x171717, .text = 0xFFFFFF, .muted = 0xC0C0C0,
     .tint = 0x4A4A4A, .tint_text = 0xFFFFFF, .accent = 0xFFCF84, .second = 0x441015,
     .blue_pushed = 0x8ED8FF, .red_pushed = 0xFFA3AA, .mark_pushed_text = 0x141414, .green = 0x3DB45A, .yellow = 0xE8C21E},
    {MARKS, .name = "Mint",
     .bg = 0x101B23, .key = 0x223743, .quiet = 0x1B2C36, .text = 0xF6F2E7, .muted = 0xABC0CA,
     .tint = 0x2A6657, .tint_text = 0x9CF5DA, .accent = 0x74E5C4, .second = 0x4F222C,
     .blue_pushed = 0x8ED8FF, .red_pushed = 0xFFA3AA, .mark_pushed_text = 0x141414, .green = 0x3DB45A, .yellow = 0xE8C21E},
    {MARKS, .name = "Ocean",
     .bg = 0x091426, .key = 0x1B3352, .quiet = 0x142740, .text = 0xF4F8FF, .muted = 0xAEC6E6,
     .tint = 0x2A5582, .tint_text = 0xB5E0FF, .accent = 0x83CAFF, .second = 0x4A1E2E,
     .blue_pushed = 0x8ED8FF, .red_pushed = 0xFFA3AA, .mark_pushed_text = 0x141414, .green = 0x3DB45A, .yellow = 0xE8C21E},
    {MARKS, .name = "Amber",
     .bg = 0x1B1410, .key = 0x3A2B21, .quiet = 0x2E221A, .text = 0xFFF0D7, .muted = 0xDBC0A0,
     .tint = 0x6B431D, .tint_text = 0xFFD899, .accent = 0xFFBE5B, .second = 0x561E1F,
     .blue_pushed = 0x8ED8FF, .red_pushed = 0xFFA3AA, .mark_pushed_text = 0x141414, .green = 0x3DB45A, .yellow = 0xE8C21E},
    {MARKS, .name = "Violet",
     .bg = 0x171222, .key = 0x32274A, .quiet = 0x271F3A, .text = 0xFBF3FF, .muted = 0xD1BBDF,
     .tint = 0x5D437C, .tint_text = 0xE8D4FF, .accent = 0xCEA4FF, .second = 0x541C2B,
     .blue_pushed = 0x8ED8FF, .red_pushed = 0xFFA3AA, .mark_pushed_text = 0x141414, .green = 0x3DB45A, .yellow = 0xE8C21E},
    {MARKS, .name = "White",
     .bg = 0xFFFFFF, .key = 0xE0E0E0, .quiet = 0xE9E9E9, .text = 0x000000, .muted = 0x404040,
     .tint = 0xC0C0C0, .tint_text = 0x000000, .accent = 0x000000, .second = 0xF3D1D4,
     .blue_pushed = 0x01496A, .red_pushed = 0x7F1D27, .mark_pushed_text = 0xFFFFFF, .green = 0x1E7D3C, .yellow = 0xE5A800},
    {MARKS, .name = "Sage",
     .bg = 0xF2F9F1, .key = 0xCBE3D0, .quiet = 0xD7EADA, .text = 0x12251B, .muted = 0x385543,
     .tint = 0x9DCBAB, .tint_text = 0x0B4A31, .accent = 0x0B593A, .second = 0xE9CDC9,
     .blue_pushed = 0x01496A, .red_pushed = 0x7F1D27, .mark_pushed_text = 0xFFFFFF, .green = 0x1E7D3C, .yellow = 0xE5A800},
    {MARKS, .name = "Sky",
     .bg = 0xF3F9FF, .key = 0xCCE2F8, .quiet = 0xD8E9FA, .text = 0x0D2036, .muted = 0x3E536B,
     .tint = 0x9CC8F0, .tint_text = 0x083F73, .accent = 0x084F91, .second = 0xEACDD4,
     .blue_pushed = 0x01496A, .red_pushed = 0x7F1D27, .mark_pushed_text = 0xFFFFFF, .green = 0x1E7D3C, .yellow = 0xE5A800},
    {MARKS, .name = "Paper",
     .bg = 0xF6F0DE, .key = 0xE3D8BF, .quiet = 0xE9DFC8, .text = 0x23201D, .muted = 0x5C5144,
     .tint = 0xD0B48C, .tint_text = 0x5E2A19, .accent = 0x843D27, .second = 0xECC6BB,
     .blue_pushed = 0x01496A, .red_pushed = 0x7F1D27, .mark_pushed_text = 0xFFFFFF, .green = 0x1E7D3C, .yellow = 0xE5A800},
    {MARKS, .name = "Rose",
     .bg = 0xFFF5F7, .key = 0xF3DAE4, .quiet = 0xF7E2EA, .text = 0x321321, .muted = 0x674151,
     .tint = 0xE7B3C8, .tint_text = 0x6B1036, .accent = 0x8C1748, .second = 0xF3CACE,
     .blue_pushed = 0x01496A, .red_pushed = 0x7F1D27, .mark_pushed_text = 0xFFFFFF, .green = 0x1E7D3C, .yellow = 0xE5A800},
};

const Skin *skin = SKINS;

void skin_use(int index) { skin = &SKINS[index >= 0 && index < SKIN_COUNT ? index : 0]; }
