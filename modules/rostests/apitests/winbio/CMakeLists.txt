
list(APPEND SOURCE
    Adapters.c
    Session.c
    testlist.c)

add_executable(winbio_apitest ${SOURCE})
set_module_type(winbio_apitest win32cui)
target_link_libraries(winbio_apitest ${PSEH_LIB})
add_importlibs(winbio_apitest winbio advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET winbio_apitest)
