
add_library(qcombtn MODULE qcombtn.c qcombtn.rc)
set_module_type(qcombtn kernelmodedriver)
target_link_libraries(qcombtn qcomspmi)
add_importlibs(qcombtn ntoskrnl hal)
add_cd_file(TARGET qcombtn DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(qcombtn qcombtn.inf)
