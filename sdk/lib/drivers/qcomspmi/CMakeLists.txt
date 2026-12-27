
add_library(qcomspmi qcomspmi.c)
add_dependencies(qcomspmi bugcodes xdk)
target_link_libraries(qcomspmi fdtdrv)
