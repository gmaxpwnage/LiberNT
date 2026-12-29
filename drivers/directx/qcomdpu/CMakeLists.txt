#
# PROJECT:     LiberNT Qualcomm display driver
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Build the Snapdragon display processor platform provider over the software GPU engine
# COPYRIGHT:   Copyright 2026 LiberNT
#

include(${REACTOS_SOURCE_DIR}/sdk/lib/drivers/softgpu/softgpu.cmake)
spec2def(qcomdpu.sys ${SOFTGPU_ENGINE_SPEC} ADD_IMPORTLIB)

add_softgpu_engine(qcomdpu_softgpu DEFINITIONS
    SOFTGPU_PLATFORM_ADAPTER_SERVICES=1
    SOFTGPU_PLATFORM_GDI_PITCH_ALIGNMENT=64)

add_library(qcomdpu MODULE
    qcomdpu.c
    panel.c
    qcomdpu.rc
    ${CMAKE_CURRENT_BINARY_DIR}/qcomdpu.def)

set_module_type(qcomdpu kernelmodedriver)
target_link_libraries(qcomdpu qcomdpu_softgpu displib fdtdrv)
add_importlibs(qcomdpu ntoskrnl hal)
add_cd_file(TARGET qcomdpu DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(qcomdpu qcomdpu.inf)
add_registry_inf(qcomdpu_reg.inf)
