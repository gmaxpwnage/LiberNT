# PROJECT:     LiberNT Phone
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Build the programs for calls and text messages
# COPYRIGHT:   Copyright 2026 LiberNT

include_directories(${LIBERNT_SOURCE_DIR}/sdk/include/libernt/idl)
add_rpc_files(client ${LIBERNT_SOURCE_DIR}/sdk/include/libernt/idl/phonesvc.idl)
add_rc_deps(phone.rc ${CMAKE_CURRENT_SOURCE_DIR}/resource.h ${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc
            ${CMAKE_CURRENT_SOURCE_DIR}/res/phone.exe.manifest)
add_executable(phone phone.cpp client.c hangup.c history.c layout.c notify.c pdu.c settings.c toastxml.c phone.rc ${CMAKE_CURRENT_BINARY_DIR}/phonesvc_c.c)
set_property(TARGET phone PROPERTY CXX_STANDARD 17)
set_property(TARGET phone PROPERTY CXX_STANDARD_REQUIRED ON)
set_module_type(phone win32gui UNICODE)
target_link_libraries(phone shellframe cpprt uuid ${PSEH_LIB})
add_importlibs(phone user32 gdi32 gdiplus shell32 comctl32 dwmapi uxtheme advapi32 cfgmgr32 combase ole32 rpcrt4 wtsapi32 msvcrt kernel32 ntdll)
add_dependencies(phone psdk)
add_cd_file(TARGET phone DESTINATION libernt/system32 FOR all)

add_executable(phonectl phonectl.c client.c pdu.c phonectl.rc ${CMAKE_CURRENT_BINARY_DIR}/phonesvc_c.c)
set_module_type(phonectl win32cui UNICODE)
target_link_libraries(phonectl ${PSEH_LIB})
add_importlibs(phonectl rpcrt4 msvcrt kernel32 ntdll)
add_cd_file(TARGET phonectl DESTINATION libernt/system32 FOR all)
