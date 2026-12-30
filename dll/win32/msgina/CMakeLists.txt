
spec2def(msgina.dll msgina.spec)

include_directories(${REACTOS_SOURCE_DIR}/sdk/include/libernt/idl)
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/libernt/idl/phonesvc.idl)

list(APPEND SOURCE
    call.c
    finger.c
    gui.c
    logonuser.c
    lsa.c
    msgina.c
    shutdown.c
    stubs.c
    tui.c
    utils.c)

list(APPEND PCH_SKIP_SOURCE
    logonui.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/phonesvc_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/msgina_stubs.c)

add_library(msgina MODULE
    ${SOURCE}
    ${PCH_SKIP_SOURCE}
    msgina.rc
    ${CMAKE_CURRENT_BINARY_DIR}/msgina.def)

set_module_type(msgina win32dll UNICODE)
target_link_libraries(msgina wine uuid bootstatus shellframe wbioclient ${PSEH_LIB} cpprt)
add_dependencies(msgina wbioclient)
add_delay_importlibs(msgina secur32 netapi32 samlib gdiplus)
add_importlibs(msgina advapi32 user32 gdi32 rpcrt4 userenv msvcrt kernel32 ntdll)
add_pch(msgina msgina.h "${PCH_SKIP_SOURCE}")
add_cd_file(TARGET msgina DESTINATION reactos/system32 FOR all)
