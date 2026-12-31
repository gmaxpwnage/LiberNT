add_rc_deps(camera.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/lang/ru-RU.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/lang/zh-CN.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/camera.exe.manifest)
add_executable(camera window.cpp capture.c layout.c list.c point.c shot.c turn.c camera.rc)
set_property(TARGET camera PROPERTY CXX_STANDARD 17)
set_property(TARGET camera PROPERTY CXX_STANDARD_REQUIRED ON)
set_module_type(camera win32gui UNICODE)
target_link_libraries(camera shellframe cpprt mfuuid uuid wine ${PSEH_LIB})
add_importlibs(camera cfgmgr32 mf mfplat mfreadwrite windowscodecs shell32 comctl32 ole32 user32 gdi32 gdiplus dwmapi uxtheme advapi32 msvcrt kernel32 ntdll)
add_dependencies(camera psdk)
add_cd_file(TARGET camera DESTINATION libernt/system32 FOR all)
