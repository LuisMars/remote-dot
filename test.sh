#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")"
mkdir -p build-test
cc -std=c11 -g -Wall -Wextra -Werror -fsanitize=address,undefined -Wl,--wrap=realloc -I test -I main \
    test/test_logic.c test/fake_kode.c main/ir_signal.c main/remote.c main/store.c main/chime.c main/motion.c main/rest.c main/pace.c -lm -o build-test/test_logic
./build-test/test_logic
