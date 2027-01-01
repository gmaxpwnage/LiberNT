list(APPEND SOURCE
    decoder.c
    driver.c
    firmware.c
    hfi.c
    memory.c
    power.c)

add_library(qcomvenus MODULE ${SOURCE} qcomvenus.rc)
set_module_type(qcomvenus kernelmodedriver)
target_link_libraries(qcomvenus fdtdrv)
add_importlibs(qcomvenus ntoskrnl hal)
add_cd_file(TARGET qcomvenus DESTINATION libernt/system32/drivers FOR all)
add_driver_inf(qcomvenus qcomvenus.inf)
