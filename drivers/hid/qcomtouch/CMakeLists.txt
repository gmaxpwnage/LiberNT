
add_library(qcomtouch MODULE qcomtouch.c qcomtouch.rc)
set_module_type(qcomtouch kernelmodedriver)
target_link_libraries(qcomtouch fdtdrv)
add_importlibs(qcomtouch hidclass ntoskrnl hal)
add_cd_file(TARGET qcomtouch DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(qcomtouch qcomtouch.inf)
