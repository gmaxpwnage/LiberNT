
add_library(qcombatt MODULE qcombatt.c qcombatt.rc)
set_module_type(qcombatt kernelmodedriver)
target_link_libraries(qcombatt qcomspmi)
add_importlibs(qcombatt battc wmilib ntoskrnl hal)
add_cd_file(TARGET qcombatt DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(qcombatt qcombatt.inf)
