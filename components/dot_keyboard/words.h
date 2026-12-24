// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "dot_keyboard.h"

enum { LOWER, UPPER, NUMBERS, SYMBOLS };

int dk_complete(const dot_keyboard *kb, size_t *start, char out[][DK_WORD_BYTES]);
