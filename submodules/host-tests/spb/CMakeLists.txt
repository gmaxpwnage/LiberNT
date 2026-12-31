# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     SPB controller driver host regression tests
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME spb.tegrai2c_packet SOURCE t_tegrai2c_packet.c COMPONENT spbcx)

set(QCOMTOUCH_SOURCE ${LIBERNT_HOST_SOURCE_ROOT}/drivers/hid/qcomtouch/qcomtouch.c)
host_extract(${CMAKE_CURRENT_BINARY_DIR}/qcomtouch_defines.h SOURCE ${QCOMTOUCH_SOURCE}
    BLOCKS "#define GCC_APCS_CLOCK_VOTE" "#define TOUCH_QUEUED_REPORTS")
host_extract(${CMAKE_CURRENT_BINARY_DIR}/qcomtouch_types.h SOURCE ${QCOMTOUCH_SOURCE}
    BLOCKS "typedef struct _RMI_REGISTER_MAP" "} TOUCH_DEVICE, *PTOUCH_DEVICE;")
host_extract(${CMAKE_CURRENT_BINARY_DIR}/qcomtouch_code.h SOURCE ${QCOMTOUCH_SOURCE}
    FUNCTIONS GeniRead GeniWrite GeniInitialize GeniAbort GeniTransfer RmiRead RmiWrite RmiReadMap RmiFindRegister
              RmiFindFunctions RmiConfigure RmiInitialize TouchPoll TouchSleepController)
add_executable(spb_qcomtouch t_qcomtouch.c ${CMAKE_CURRENT_BINARY_DIR}/qcomtouch_defines.h
    ${CMAKE_CURRENT_BINARY_DIR}/qcomtouch_types.h ${CMAKE_CURRENT_BINARY_DIR}/qcomtouch_code.h)
target_compile_options(spb_qcomtouch PRIVATE -std=gnu11 -g -Wall -Wno-unused-function -fsanitize=address,undefined)
target_link_options(spb_qcomtouch PRIVATE -fsanitize=address,undefined)
target_include_directories(spb_qcomtouch PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${LIBERNT_HOST_SOURCE_ROOT}/drivers/hid/qcomtouch)
add_test(NAME spb.qcomtouch COMMAND spb_qcomtouch)
host_c_test(NAME spb.acpi_gsb_region SOURCE t_acpi_gsb_region.c COMPONENT acpi DEFINES ACPI_USE_SYSTEM_INTTYPES)
