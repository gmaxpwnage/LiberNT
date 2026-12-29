# PROJECT:     LiberNT Qualcomm Sensor HID Driver
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Build the driver for the sensors behind the audio processor
# COPYRIGHT:   Copyright 2026 LiberNT

add_library(qcomsensor MODULE qcomsensor.c qcomsensor.rc)
set_module_type(qcomsensor kernelmodedriver)
add_importlibs(qcomsensor hidclass ntoskrnl hal)
add_cd_file(TARGET qcomsensor DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(qcomsensor qcomsensor.inf)
