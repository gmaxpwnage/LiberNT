# PROJECT:     LiberNT Phone Service
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Build the service for calls and text messages
# COPYRIGHT:   Copyright 2026 LiberNT

set(PHONE_DIR ${LIBERNT_SOURCE_DIR}/base/applications/phone)
include_directories(${LIBERNT_SOURCE_DIR}/sdk/include/libernt/idl ${PHONE_DIR})
add_rpc_files(server ${LIBERNT_SOURCE_DIR}/sdk/include/libernt/idl/phonesvc.idl)
spec2def(phoneservice.dll phoneservice.spec)

add_library(phoneservice MODULE
    phonesvc.c
    line.c
    proximity.c
    radio.c
    server.c
    store.c
    ${LIBERNT_SOURCE_DIR}/base/services/sensorservice/sensor.c
    ${PHONE_DIR}/history.c
    ${PHONE_DIR}/pdu.c
    phonesvc.rc
    ${CMAKE_CURRENT_BINARY_DIR}/phonesvc_s.c
    ${CMAKE_CURRENT_BINARY_DIR}/phoneservice.def)
set_module_type(phoneservice win32dll UNICODE)
target_link_libraries(phoneservice ${PSEH_LIB})
add_importlibs(phoneservice advapi32 cfgmgr32 hid rpcrt4 shell32 user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET phoneservice DESTINATION libernt/system32 FOR all)
