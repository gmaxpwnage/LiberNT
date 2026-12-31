# PROJECT:     LiberNT Qualcomm Bluetooth
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Build the Sargo Bluetooth transport
# COPYRIGHT:   Copyright 2026 LiberNT

add_library(qcah4 MODULE driver.c transport.c)
set_module_type(qcah4 kmdfdriver)
target_link_libraries(qcah4 fdtdrv libcntpr ${PSEH_LIB})
add_importlibs(qcah4 ntoskrnl hal)
add_cd_file(TARGET qcah4 DESTINATION libernt/system32/drivers NO_CAB FOR all)
add_driver_inf(qcah4 qcah4.inf)

set(QCA_BT_FIRMWARE_DIR "" CACHE PATH "WCN3990 crbtfw21.tlv and crnv21.bin directory")
if(QCA_BT_FIRMWARE_DIR)
    message(WARNING "QCA_BT_FIRMWARE_DIR is set: images of this build hold files that belong to others. Never share them. Without it, fwimport.exe copies the files from the phone itself.")
    foreach(file crbtfw21.tlv crnv21.bin)
        add_cd_file(FILE ${QCA_BT_FIRMWARE_DIR}/${file} DESTINATION libernt/system32/drivers/qca NO_CAB FOR all)
    endforeach()
endif()
