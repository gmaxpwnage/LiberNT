add_definitions(-DNDIS620_MINIPORT -DNDIS_MINIPORT_DRIVER -DNDIS_LEGACY_DRIVER=1)

add_library(qcomcell MODULE qcomcell.c traffic.c requests.c broadband.c answers.c frames.c qcomcell.rc)
set_module_type(qcomcell kernelmodedriver)
add_importlibs(qcomcell ndis ntoskrnl hal)
add_cd_file(TARGET qcomcell DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(qcomcell netqcomcell.inf)
