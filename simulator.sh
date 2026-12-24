#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# ./simulator.sh opens the app in a window; --test runs the UI tests; --smoke needs no window.
set -euo pipefail
cd "$(dirname "$0")"
lv=managed_components/lvgl__lvgl
fonts=managed_components/kodediy__kui/fonts/src
if [[ ! -f $lv/lvgl.h || ! -f $fonts/kui_font_title.c ]]; then
    echo "Fetch the app's dependencies with idf.py reconfigure first." >&2
    exit 1
fi
for tool in cmake ninja; do
    if ! command -v "$tool" >/dev/null; then
        for exe in "$HOME"/.espressif/tools/"$tool"/*/{bin/,}"$tool"; do
            if [[ -x "$exe" ]]; then export PATH="$(dirname "$exe"):$PATH"; break; fi
        done
    fi
done
flags=(-DLV_CONF_SKIP=1 -DLV_FONT_MONTSERRAT_24=1 -DLV_FONT_MONTSERRAT_32=1
       -DLV_FONT_MONTSERRAT_48=1 -DLV_MEM_SIZE=524288)
cmake -G Ninja -S "$lv" -B build-sim/lv -DLV_CONF_SKIP=ON -DCONFIG_LV_BUILD_DEMOS=OFF \
    -DCONFIG_LV_BUILD_EXAMPLES=OFF -DCONFIG_LV_USE_THORVG_INTERNAL=OFF \
    -DCONFIG_LV_USE_THORVG=OFF -DLV_BUILD_INSTALL=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    "-DCMAKE_C_FLAGS=${flags[*]}" >/dev/null
cmake --build build-sim/lv --parallel 4 | tail -1
kui=managed_components/kodediy__kui
common=(-std=c11 -g -O1 -Wall -Wextra -Werror -I main -I "$lv" -I "$kui/core/include" -I "$kui/multitap/include"
        -I ../dot-keyboard/components/dot_keyboard/include "${flags[@]}"
        main/ir_signal.c main/remote.c main/ui.c main/teach.c main/faces.c main/typing.c main/edit.c
        ../dot-keyboard/components/dot_keyboard/dot_keyboard.c ../dot-keyboard/components/dot_keyboard/words.c
        "$kui"/multitap/src/kui_multitap.c
        "$fonts"/kui_font_{title,name,button,digits_26,digits_28,digits_34}.c
        "$kui"/images/src/kui_glyph_{power_40,spk0_40,spk2_40,sun3_40,apps_30,chev_l_30}.c)
if [[ ${1:-} == --test ]]; then
    cc "${common[@]}" test/test_ui.c build-sim/lv/liblvgl.a -lm -o build-sim/test_ui
    build-sim/test_ui build-sim
else
    cc -shared -fPIC "${common[@]}" sim/device.c build-sim/lv/liblvgl.a -lm -o build-sim/device.so
    python3 sim/desktop.py "$@"
fi
