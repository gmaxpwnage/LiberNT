spec2def(qcomfpengine.dll qcomfpengine.spec)

add_library(qcomfpengine MODULE
    engine.c
    qcomfpengine.rc
    ${CMAKE_CURRENT_BINARY_DIR}/qcomfpengine.def)
set_module_type(qcomfpengine win32dll UNICODE)
add_importlibs(qcomfpengine msvcrt kernel32 ntdll)
add_cd_file(TARGET qcomfpengine DESTINATION libernt/system32/WinBioPlugIns FOR all)
