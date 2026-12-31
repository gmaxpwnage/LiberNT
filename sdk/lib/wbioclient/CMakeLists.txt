# PROJECT:     LiberNT Windows Biometric Service client library
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Build the calls to the biometric service
# COPYRIGHT:   Copyright 2026 LiberNT

include_directories(${LIBERNT_SOURCE_DIR}/sdk/include/libernt/idl)
add_rpc_files(client ${LIBERNT_SOURCE_DIR}/sdk/include/libernt/idl/wbiosrvc.idl)
add_library(wbioclient consent.c wbioclient.c ${CMAKE_CURRENT_BINARY_DIR}/wbiosrvc_c.c)
target_include_directories(wbioclient INTERFACE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(wbioclient INTERFACE ${PSEH_LIB})
add_dependencies(wbioclient xdk psdk)
