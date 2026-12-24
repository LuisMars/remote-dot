# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(SRCS "app_main.c" "ui.c" "faces.c" "ir_signal.c" "remote.c" "store.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES kode kscreen klog dot_keyboard)
