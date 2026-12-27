
list(APPEND SOURCE
    capture.c
    convert.c
    guid.c
    power.c
    qcomcam.c
    receive.c
    resource.c
    sensor.c
    serial.c
    stream.c)

add_library(qcomcam MODULE ${SOURCE} qcomcam.rc)
set_module_type(qcomcam kernelmodedriver)
target_link_libraries(qcomcam qcomspmi fdtdrv libcntpr)
add_importlibs(qcomcam ks ntoskrnl hal)
add_cd_file(TARGET qcomcam DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(qcomcam qcomcam.inf)
