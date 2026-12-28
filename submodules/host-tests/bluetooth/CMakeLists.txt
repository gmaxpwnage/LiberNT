# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Bluetooth driver host regression tests
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME bluetooth.a2dp_shutdown_events SOURCE t_a2dp_shutdown_events.c COMPONENT btha2dp)
host_c_test(NAME bluetooth.bthusb_pending_reads SOURCE t_bthusb_pending_reads.c COMPONENT bthusb)
host_c_test(NAME bluetooth.vbthhci_d0exit_ready SOURCE t_vbthhci_d0exit_ready.c COMPONENT vbthhci)

host_extract(${CMAKE_CURRENT_BINARY_DIR}/rtk_core_code.h
    SOURCE ${REACTOS_HOST_SOURCE_ROOT}/sdk/lib/drivers/rtkbtfw/rtkbtfw.c
    BLOCKS "#define RTK_EPATCH_SIGNATURE" "#define RTK_DOWNLOAD_CHUNK"
    FUNCTIONS RtkBtGet16 RtkBtGet32 RtkBtPut32 RtkBtFixUartConfig RtkBtFindCorePatch? RtkBtBuildPatch)
add_executable(rtk_core t_rtk_core.c ${CMAKE_CURRENT_BINARY_DIR}/rtk_core_code.h)
target_include_directories(rtk_core PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME bluetooth.rtk_core COMMAND rtk_core)

host_extract(${CMAKE_CURRENT_BINARY_DIR}/qcah4_command.h
    SOURCE ${REACTOS_HOST_SOURCE_ROOT}/drivers/bluetooth/qcah4/driver.c
    FUNCTIONS QcaCommand)
add_executable(qcah4_test t_qcah4.c ${CMAKE_CURRENT_BINARY_DIR}/qcah4_command.h)
target_include_directories(qcah4_test PRIVATE ${CMAKE_CURRENT_BINARY_DIR}
    ${REACTOS_HOST_SOURCE_ROOT}/drivers/bluetooth/qcah4)
add_test(NAME bluetooth.qcah4 COMMAND qcah4_test)

add_executable(sdm670_power t_sdm670_power.c)
target_include_directories(sdm670_power PRIVATE ${REACTOS_HOST_SOURCE_ROOT}/sdk/include/libernt/drivers)
add_test(NAME bluetooth.sdm670_power COMMAND sdm670_power)

host_extract(${CMAKE_CURRENT_BINARY_DIR}/qcah4_tx.h
    SOURCE ${REACTOS_HOST_SOURCE_ROOT}/drivers/bluetooth/qcah4/transport.c
    FUNCTIONS QcaTransmit)
add_executable(qcah4_tx t_qcah4_tx.c ${CMAKE_CURRENT_BINARY_DIR}/qcah4_tx.h)
target_include_directories(qcah4_tx PRIVATE ${CMAKE_CURRENT_BINARY_DIR}
    ${REACTOS_HOST_SOURCE_ROOT}/drivers/bluetooth/qcah4)
add_test(NAME bluetooth.qcah4_tx COMMAND qcah4_tx)

host_extract(${CMAKE_CURRENT_BINARY_DIR}/qcah4_start.h
    SOURCE ${REACTOS_HOST_SOURCE_ROOT}/drivers/bluetooth/qcah4/transport.c
    FUNCTIONS QcaOpenLater? QcaStart QcaStop)
add_executable(qcah4_start t_qcah4_start.c ${CMAKE_CURRENT_BINARY_DIR}/qcah4_start.h)
target_include_directories(qcah4_start PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME bluetooth.qcah4_start COMMAND qcah4_start)
