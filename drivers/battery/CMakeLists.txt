
add_subdirectory(battc)
if((ARCH STREQUAL "arm64") AND APPLE_SILICON_SUPPORT)
    add_subdirectory(applebatt)
endif()
if((ARCH STREQUAL "arm64") AND PIXEL3A_SUPPORT)
    add_subdirectory(qcombatt)
endif()
