# PROJECT:     LiberNT Windows Biometric Framework client
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Build winbio.dll
# COPYRIGHT:   Copyright 2026 LiberNT

include_directories(${REACTOS_SOURCE_DIR}/sdk/include/libernt/idl)
spec2def(winbio.dll winbio.spec ADD_IMPORTLIB)

add_library(winbio MODULE
    account.c
    api.c
    session.c
    winbio.rc
    ${CMAKE_CURRENT_BINARY_DIR}/winbio.def)
set_module_type(winbio win32dll UNICODE)
target_link_libraries(winbio wbioclient ${PSEH_LIB})
add_dependencies(winbio wbioclient)
add_delay_importlibs(winbio credui)
add_importlibs(winbio advapi32 rpcrt4 user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET winbio DESTINATION reactos/system32 FOR all)
