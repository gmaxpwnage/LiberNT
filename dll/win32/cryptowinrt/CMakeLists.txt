include_directories(${LIBERNT_SOURCE_DIR}/sdk/include/libernt/idl)
spec2def(cryptowinrt.dll cryptowinrt.spec)
add_idl_headers(cryptowinrt_private_idl async_private.idl)

list(APPEND SOURCE
    async.c
    buffer.c
    credentials.c
    cryptowinrt.rc
    keycredential.c
    main.c
    publickey.c
    publickey.h
    private.h)

add_library(cryptowinrt MODULE
    ${SOURCE}
    ${CMAKE_CURRENT_BINARY_DIR}/cryptowinrt.def
    ${CMAKE_CURRENT_BINARY_DIR}/cryptowinrt_stubs.c)

add_idl_reg_scripts(cryptowinrt winrt classes.idl)
add_dependencies(cryptowinrt cryptowinrt_private_idl wbioclient)
set_module_type(cryptowinrt win32dll)
target_compile_definitions(cryptowinrt PRIVATE __WINESRC__)
target_link_libraries(cryptowinrt uuid wbioclient ${PSEH_LIB} wine wine_dll_canunload)
add_importlibs(cryptowinrt combase bcrypt rpcrt4 advapi32 user32 msvcrt kernel32 ntdll)
add_delay_importlibs(cryptowinrt crypt32)
add_cd_file(TARGET cryptowinrt DESTINATION libernt/system32 FOR all)
set_wine_module_FIXME(cryptowinrt)
