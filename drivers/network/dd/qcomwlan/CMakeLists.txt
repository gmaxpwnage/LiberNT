add_definitions(-DNDIS620_MINIPORT -DNDIS_MINIPORT_DRIVER -DNDIS_LEGACY_DRIVER=1)

add_library(qcomwlan MODULE qcomwlan.c hardware.c stream.c firmware.c connection.c traffic.c requests.c networks.c association.c pipes.c endpoints.c commands.c data.c link.c qcomwlan.rc)
set_module_type(qcomwlan kernelmodedriver)
target_link_libraries(qcomwlan fdtdrv)
add_importlibs(qcomwlan ndis ntoskrnl hal)
add_cd_file(TARGET qcomwlan DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(qcomwlan netqcomwlan.inf)
