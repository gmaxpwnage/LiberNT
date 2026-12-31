# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Sign-in screen password decision host test
# COPYRIGHT:   Copyright 2026 mikuta0407 <mikuta0407@mikuta0407.net>

enable_language(CXX)
host_c_test(NAME msgina.logonuser SOURCE test.c COMPONENT msgina)

host_c_test(NAME msgina.wallpaper SOURCE t_wallpaper.cpp COMPONENT msgina SOURCES registry.c
    INCLUDES ${LIBERNT_HOST_SOURCE_ROOT}/dll/win32/advapi32 ${LIBERNT_BINARY_DIR}/dll/win32/advapi32)

set(lift "${CMAKE_CURRENT_BINARY_DIR}/keyboard_lift.h")
host_extract("${lift}" SOURCE "${LIBERNT_HOST_SOURCE_ROOT}/dll/win32/msgina/logonui.cpp" FUNCTIONS KeyboardLift)
add_executable(msgina_keyboard t_keyboard.c "${lift}")
target_include_directories(msgina_keyboard PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_options(msgina_keyboard PRIVATE -Wall -Wextra -Werror)
add_test(NAME msgina.keyboard COMMAND msgina_keyboard)

set(place "${CMAKE_CURRENT_BINARY_DIR}/place_call.h")
host_extract("${place}" SOURCE "${LIBERNT_HOST_SOURCE_ROOT}/dll/win32/msgina/logonui.cpp" FUNCTIONS PlaceCall)
add_executable(msgina_callcard t_callcard.c "${place}")
target_include_directories(msgina_callcard PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_options(msgina_callcard PRIVATE -Wall -Wextra -Werror)
add_test(NAME msgina.callcard COMMAND msgina_callcard)

host_c_test(NAME msgina.call SOURCE t_call.c DEFINES _WINSOCKAPI_ _WINSOCK2API_ INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../phone/stubs)
