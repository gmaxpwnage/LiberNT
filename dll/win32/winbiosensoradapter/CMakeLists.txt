# PROJECT:     LiberNT Windows Biometric Framework
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Build the sensor adapter for every driver with the Windows biometric driver interface
# COPYRIGHT:   Copyright 2026 LiberNT

spec2def(winbiosensoradapter.dll winbiosensoradapter.spec)

add_library(winbiosensoradapter MODULE
    adapter.c
    winbiosensoradapter.rc
    ${CMAKE_CURRENT_BINARY_DIR}/winbiosensoradapter.def)
set_module_type(winbiosensoradapter win32dll UNICODE)
add_importlibs(winbiosensoradapter msvcrt kernel32 ntdll)
add_cd_file(TARGET winbiosensoradapter DESTINATION libernt/system32/WinBioPlugIns FOR all)
