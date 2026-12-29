# PROJECT:     LiberNT Sensor Service
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Build the service that follows the sensors of the device
# COPYRIGHT:   Copyright 2026 LiberNT

spec2def(sensorservice.dll sensorservice.spec)
add_library(sensorservice MODULE
    sensorservice.c
    sensor.c
    light.c
    sensorservice.rc
    ${CMAKE_CURRENT_BINARY_DIR}/sensorservice.def)
set_module_type(sensorservice win32dll UNICODE)
add_importlibs(sensorservice advapi32 cfgmgr32 hid user32 win32u msvcrt kernel32 ntdll)
add_cd_file(TARGET sensorservice DESTINATION reactos/system32 FOR all)
