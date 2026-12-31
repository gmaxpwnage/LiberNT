# PROJECT:     LiberNT Windows Biometric Framework
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Build the storage adapter that keeps the fingers in a file
# COPYRIGHT:   Copyright 2026 LiberNT

spec2def(winbiostorageadapter.dll winbiostorageadapter.spec)

add_library(winbiostorageadapter MODULE
    adapter.c
    database.c
    files.c
    winbiostorageadapter.rc
    ${CMAKE_CURRENT_BINARY_DIR}/winbiostorageadapter.def)
set_module_type(winbiostorageadapter win32dll UNICODE)
add_importlibs(winbiostorageadapter advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET winbiostorageadapter DESTINATION libernt/system32/WinBioPlugIns FOR all)
