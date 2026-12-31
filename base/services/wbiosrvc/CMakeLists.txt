# PROJECT:     LiberNT Windows Biometric Service
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Build the service that shares the fingerprint sensor
# COPYRIGHT:   Copyright 2026 LiberNT

include_directories(${LIBERNT_SOURCE_DIR}/sdk/include/libernt/idl)
add_rpc_files(server ${LIBERNT_SOURCE_DIR}/sdk/include/libernt/idl/wbiosrvc.idl)
spec2def(wbiosrvc.dll wbiosrvc.spec)

add_library(wbiosrvc MODULE
    core.c
    engine.c
    files.c
    keys.c
    pipeline.c
    sensor.c
    server.c
    store.c
    wbiosrvc.c
    wbiosrvc.rc
    ${CMAKE_CURRENT_BINARY_DIR}/wbiosrvc_s.c
    ${CMAKE_CURRENT_BINARY_DIR}/wbiosrvc.def)
set_module_type(wbiosrvc win32dll UNICODE)
target_link_libraries(wbiosrvc ${PSEH_LIB})
add_importlibs(wbiosrvc advapi32 bcrypt cfgmgr32 user32 rpcrt4 msvcrt kernel32 ntdll)
add_cd_file(TARGET wbiosrvc DESTINATION libernt/system32 FOR all)
