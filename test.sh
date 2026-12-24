#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")"
mkdir -p build-test
cc -std=c11 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I test -I main \
    test/test_logic.c main/ir_signal.c main/remote.c -o build-test/test_logic
./build-test/test_logic
