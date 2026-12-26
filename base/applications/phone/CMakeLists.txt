# PROJECT:     LiberNT Phone
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Build the programs for calls and text messages
# COPYRIGHT:   Copyright 2026 LiberNT

add_rc_deps(phone.rc ${CMAKE_CURRENT_SOURCE_DIR}/resource.h ${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc)
add_executable(phone phone.c client.c pdu.c phone.rc)
set_module_type(phone win32gui UNICODE)
add_importlibs(phone shell32 user32 gdi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET phone DESTINATION reactos/system32 FOR all)

add_executable(phonectl phonectl.c client.c pdu.c phonectl.rc)
set_module_type(phonectl win32cui UNICODE)
add_importlibs(phonectl msvcrt kernel32 ntdll)
add_cd_file(TARGET phonectl DESTINATION reactos/system32 FOR all)
