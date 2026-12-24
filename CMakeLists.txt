# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)

# The chip has to be known before the board settings can be fetched.
set(IDF_TARGET esp32p4)

# Board settings travel with the SDK. On a clean checkout the component manager has not fetched them
# yet when SDKCONFIG_DEFAULTS is read, so configure once in a throwaway folder first.
set(KBSP_BOARD
    "${CMAKE_CURRENT_LIST_DIR}/managed_components/kodediy__kbsp/sdkconfig.board")

if(NOT EXISTS "${KBSP_BOARD}" AND NOT KBSP_FETCH_PASS)
    message(STATUS "Fetching the SDK and the board settings (first build only)")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -G "${CMAKE_GENERATOR}"
                -S "${CMAKE_CURRENT_LIST_DIR}"
                -B "${CMAKE_BINARY_DIR}/kbsp_fetch"
                -DKBSP_FETCH_PASS=ON
                "-DSDKCONFIG=${CMAKE_BINARY_DIR}/kbsp_fetch/sdkconfig"
        RESULT_VARIABLE KBSP_FETCH_RC)
    file(REMOVE_RECURSE "${CMAKE_BINARY_DIR}/kbsp_fetch")
    if(NOT EXISTS "${KBSP_BOARD}")
        message(FATAL_ERROR "The SDK could not be fetched (cmake ended with ${KBSP_FETCH_RC}).")
    endif()
endif()

if(EXISTS "${KBSP_BOARD}")
    set(SDKCONFIG_DEFAULTS "${KBSP_BOARD};${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
else()
    set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
endif()

# NFC tags open remotes. The reader's code includes ST's RFAL, under ST's own licence (see NOTICE.md):
# -DREMOTE_DOT_NFC=OFF builds the app without it.
option(REMOTE_DOT_NFC "Open remotes with NFC tags" ON)
if(REMOTE_DOT_NFC)
    list(APPEND SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.nfc")
elseif(NOT DEFINED SDKCONFIG)
    set(SDKCONFIG "${CMAKE_BINARY_DIR}/sdkconfig")   # its own, so that the two builds do not share one
endif()

if(NOT DEFINED PROJECT_VER)
    set(PROJECT_VER "1.0.0")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# The launcher tracks the app by this name. Keep it stable across updates.
project(remote_dot)
