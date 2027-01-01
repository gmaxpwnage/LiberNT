# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Bluetooth driver host regression tests
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME bluetooth.a2dp_shutdown_events SOURCE t_a2dp_shutdown_events.c COMPONENT btha2dp)
host_c_test(NAME bluetooth.a2dp_stop_position SOURCE t_a2dp_stop_position.c COMPONENT btha2dp)
host_c_test(NAME bluetooth.bthusb_pending_reads SOURCE t_bthusb_pending_reads.c COMPONENT bthusb)
host_c_test(NAME bluetooth.vbthhci_d0exit_ready SOURCE t_vbthhci_d0exit_ready.c COMPONENT vbthhci)

host_c_test(NAME bluetooth.rtk_core SOURCE t_rtk_core.c COMPONENT rtkbtfw)

set(RSNA ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/drivers/rsna_supplicant)
host_c_test(NAME bluetooth.pairing SOURCE t_pairing.c COMPONENT bthmini
    SOURCES ${RSNA}/rsna_aes.c ${RSNA}/rsna_cmac.c ${RSNA}/rsna_p256.c)

enable_language(CXX)
host_c_test(NAME bluetooth.tray_radio SOURCE t_tray_radio.cpp COMPONENT explorer
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../explorer/include ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/atl
    DEFINES _ATL_NO_EXCEPTIONS)
host_c_test(NAME bluetooth.scan_removal SOURCE t_scan_removal.cpp COMPONENT systemsettings
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../explorer/include ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/atl
    DEFINES _ATL_NO_EXCEPTIONS)
host_c_test(NAME bluetooth.gatt SOURCE t_gatt.c COMPONENT bthmini)
host_c_test(NAME bluetooth.sdp_one_channel SOURCE t_sdp_one_channel.c COMPONENT bthmini)
host_c_test(NAME bluetooth.comport_cleanup_order SOURCE t_comport_cleanup_order.c COMPONENT bthmini)
host_c_test(NAME bluetooth.authremove SOURCE t_authremove.c COMPONENT bluetoothapis)
host_c_test(NAME bluetooth.device_info SOURCE t_device_info.c COMPONENT bluetoothapis)

host_extract(${CMAKE_CURRENT_BINARY_DIR}/qcah4_command.h
    SOURCE ${LIBERNT_HOST_SOURCE_ROOT}/drivers/bluetooth/qcah4/driver.c
    FUNCTIONS QcaCommand)
add_executable(qcah4_test t_qcah4.c ${CMAKE_CURRENT_BINARY_DIR}/qcah4_command.h)
target_include_directories(qcah4_test PRIVATE ${CMAKE_CURRENT_BINARY_DIR}
    ${LIBERNT_HOST_SOURCE_ROOT}/drivers/bluetooth/qcah4)
add_test(NAME bluetooth.qcah4 COMMAND qcah4_test)

add_executable(sdm670_power t_sdm670_power.c)
target_include_directories(sdm670_power PRIVATE ${LIBERNT_HOST_SOURCE_ROOT}/sdk/include/libernt/drivers)
add_test(NAME bluetooth.sdm670_power COMMAND sdm670_power)

host_extract(${CMAKE_CURRENT_BINARY_DIR}/qcah4_tx.h
    SOURCE ${LIBERNT_HOST_SOURCE_ROOT}/drivers/bluetooth/qcah4/transport.c
    FUNCTIONS QcaTransmit)
add_executable(qcah4_tx t_qcah4_tx.c ${CMAKE_CURRENT_BINARY_DIR}/qcah4_tx.h)
target_include_directories(qcah4_tx PRIVATE ${CMAKE_CURRENT_BINARY_DIR}
    ${LIBERNT_HOST_SOURCE_ROOT}/drivers/bluetooth/qcah4)
add_test(NAME bluetooth.qcah4_tx COMMAND qcah4_tx)

host_extract(${CMAKE_CURRENT_BINARY_DIR}/qcah4_start.h
    SOURCE ${LIBERNT_HOST_SOURCE_ROOT}/drivers/bluetooth/qcah4/transport.c
    FUNCTIONS QcaOpenLater? QcaStart QcaStop)
add_executable(qcah4_start t_qcah4_start.c ${CMAKE_CURRENT_BINARY_DIR}/qcah4_start.h)
target_include_directories(qcah4_start PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME bluetooth.qcah4_start COMMAND qcah4_start)
