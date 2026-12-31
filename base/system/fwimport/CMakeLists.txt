
add_executable(fwimport WIN32 fwimport.c import.c volume.c files.c fwimport.rc)
set_module_type(fwimport nativecui)
target_link_libraries(fwimport nt)
add_importlibs(fwimport ntdll)
add_cd_file(TARGET fwimport DESTINATION libernt/system32 FOR all)
