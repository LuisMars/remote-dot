# From https://github.com/LuisMars/dot-keyboard, newer than release 0.4.0. Without the dictionary downloads.
idf_component_register(SRCS "dot_keyboard.c" "words.c"
    INCLUDE_DIRS "include" REQUIRES kui)
