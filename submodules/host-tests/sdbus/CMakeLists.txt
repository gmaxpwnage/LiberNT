# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     SD bus driver host regression tests
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME sdbus.power_clock_order SOURCE t_power_clock_order.c COMPONENT sdbus
            INCLUDES ${LIBERNT_HOST_SOURCE_ROOT})
host_c_test(NAME sdbus.adma2_tegra SOURCE t_adma2_tegra.c COMPONENT sdbus
            SOURCES ${LIBERNT_HOST_SOURCE_ROOT}/drivers/bus/sd/hardware.c)
host_c_test(NAME sdbus.amd_emmc SOURCE t_amd_emmc.c COMPONENT sdbus)

host_extract(${CMAKE_CURRENT_BINARY_DIR}/sdbus_write_fence_code.h SOURCE ${LIBERNT_HOST_SOURCE_ROOT}/drivers/bus/sd/request.c
    FUNCTIONS SdBusWriteFenceAllows SdBusRequestPassesWriteFence)
add_executable(sdbus_write_fence t_write_fence.c ${CMAKE_CURRENT_BINARY_DIR}/sdbus_write_fence_code.h)
target_compile_options(sdbus_write_fence PRIVATE -std=gnu11 -g -Wall -Wno-unused-function)
target_include_directories(sdbus_write_fence PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME sdbus.write_fence COMMAND sdbus_write_fence)

host_extract(${CMAKE_CURRENT_BINARY_DIR}/sdbus_protected_code.h SOURCE ${LIBERNT_HOST_SOURCE_ROOT}/drivers/bus/sd/protected.c
    FUNCTIONS SdBusProtectedTransfer SdBusFindEmmc SdBusProtectedStorage)
host_c_test(NAME sdbus.protected SOURCE t_protected.c SOURCES ${CMAKE_CURRENT_BINARY_DIR}/sdbus_protected_code.h INCLUDES ${CMAKE_CURRENT_BINARY_DIR})

host_extract(${CMAKE_CURRENT_BINARY_DIR}/sdbus_qcom_code.h SOURCE ${LIBERNT_HOST_SOURCE_ROOT}/drivers/bus/sd/enum.c
    FUNCTIONS SdBusProgramClock)
host_c_test(NAME sdbus.qcom SOURCE t_qcom.c COMPONENT sdbus SOURCES ${CMAKE_CURRENT_BINARY_DIR}/sdbus_qcom_code.h
            INCLUDES ${CMAKE_CURRENT_BINARY_DIR})
