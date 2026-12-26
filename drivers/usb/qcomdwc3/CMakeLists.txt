
add_library(qcomdwc3 MODULE qcomdwc3.c qcomdwc3.rc)
set_module_type(qcomdwc3 kernelmodedriver)
target_link_libraries(qcomdwc3 fdtdrv)
add_importlibs(qcomdwc3 ntoskrnl hal)
add_cd_file(TARGET qcomdwc3 DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(qcomdwc3 qcomdwc3.inf)
