# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(SRCS "app_main.c" "ui.c" "teach.c" "faces.c" "icons.c" "skin.c" "typing.c" "edit.c" "ir_signal.c" "remote.c" "store.c" "chime.c" "motion.c" "rest.c" "pace.c" "pick.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES kaos kode kode_sys kdrv kscreen klog dot_keyboard)
if(REMOTE_DOT_NFC)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE REMOTE_DOT_NFC=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE REMOTE_DOT_NFC=0)
endif()
# idf.py -DREMOTE_DOT_PREVIEW=1 -B build-preview build: sample remotes, nothing sent or stored.
if(REMOTE_DOT_PREVIEW)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE REMOTE_DOT_PREVIEW=1)
endif()
