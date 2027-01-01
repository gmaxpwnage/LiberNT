#[=[
PROJECT:     LiberNT host tests
LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
PURPOSE:     Build the shell32 host tests
COPYRIGHT:   Copyright 2026 LiberNT
]=]

enable_language(CXX)

host_c_test(NAME shell32.icon_lock SOURCE t_icon_lock.cpp
    INCLUDES ${LIBERNT_HOST_SOURCE_ROOT}/submodules/host-tests/explorer/include ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/atl ${LIBERNT_HOST_SOURCE_ROOT}/dll/win32/shell32
    DEFINES _ATL_NO_EXCEPTIONS UNICODE _UNICODE
    OPTIONS -fno-access-control)

host_c_test(NAME shell32.background_icons SOURCE t_background_icons.cpp
    INCLUDES ${LIBERNT_HOST_SOURCE_ROOT}/submodules/host-tests/explorer/include ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/atl ${LIBERNT_HOST_SOURCE_ROOT}/dll/win32/shell32
    DEFINES _ATL_NO_EXCEPTIONS UNICODE _UNICODE)
# The socket headers collide with those of the host
host_c_test(NAME shell32.copy_move_menu SOURCE t_copy_move_menu.cpp
    SOURCES ../shelllink/guids.c ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/uuid/undoc.c
    INCLUDES ${LIBERNT_HOST_SOURCE_ROOT}/submodules/host-tests/explorer/include ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/atl
             ${LIBERNT_HOST_SOURCE_ROOT}/dll/win32/shell32 ${LIBERNT_HOST_SOURCE_ROOT}/base/shell/shellframe
    DEFINES _ATL_NO_EXCEPTIONS UNICODE _UNICODE _WINSOCKAPI_ _WINSOCK2API_
    OPTIONS -fsanitize=address -fno-omit-frame-pointer LIBS -fsanitize=address)

host_c_test(NAME shell32.default_context_menu SOURCE t_default_context_menu.cpp
    SOURCES ../shelllink/guids.c ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/uuid/undoc.c
    INCLUDES ${LIBERNT_HOST_SOURCE_ROOT}/submodules/host-tests/explorer/include ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/atl
             ${LIBERNT_HOST_SOURCE_ROOT}/dll/win32/shell32 ${LIBERNT_HOST_SOURCE_ROOT}/base/shell/shellframe
    DEFINES _ATL_NO_EXCEPTIONS UNICODE _UNICODE _WINSOCKAPI_ _WINSOCK2API_
    OPTIONS -fsanitize=address -fno-omit-frame-pointer LIBS -fsanitize=address)

host_c_test(NAME shell32.data_object SOURCE t_data_object.cpp
    SOURCES ../shelllink/guids.c ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/uuid/undoc.c
    INCLUDES ${LIBERNT_HOST_SOURCE_ROOT}/submodules/host-tests/explorer/include ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/atl
             ${LIBERNT_HOST_SOURCE_ROOT}/dll/win32/shell32
    DEFINES _ATL_NO_EXCEPTIONS UNICODE _UNICODE _WINSOCKAPI_ _WINSOCK2API_
    OPTIONS -fsanitize=address -fno-omit-frame-pointer LIBS -fsanitize=address)

host_c_test(NAME shell32.change_ticket SOURCE t_change_ticket.cpp COMPONENT shell32
    INCLUDES ${LIBERNT_HOST_SOURCE_ROOT}/submodules/host-tests/explorer/include ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/atl
    DEFINES _ATL_NO_EXCEPTIONS UNICODE _UNICODE OPTIONS -fno-access-control)

host_c_test(NAME shell32.desktop_icon_places SOURCE t_desktop_icon_places.cpp COMPONENT shell32
    INCLUDES ${LIBERNT_HOST_SOURCE_ROOT}/submodules/host-tests/explorer/include ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/atl
    DEFINES _ATL_NO_EXCEPTIONS UNICODE _UNICODE OPTIONS -fno-access-control)

set(Desktop ${LIBERNT_HOST_SOURCE_ROOT}/dll/win32/shell32/shelldesktop/CDesktopBrowser.cpp)
host_extract(${CMAKE_CURRENT_BINARY_DIR}/desktop_layout_types.h SOURCE ${Desktop}
    BLOCKS "/* The work areas of the monitors" "} DESKTOP_ICON_LAYOUT")
host_extract(${CMAKE_CURRENT_BINARY_DIR}/desktop_layout_code.h SOURCE ${Desktop}
    BLOCKS "static UINT FindMonitor(" "}" "static BOOL SameMonitors(" "}" "static BOOL SameLayout(" "}" "static INT FindIconName(" "}"
           "static INT FindSameIcon(" "}" "static INT FindIcon(" "}"
           "static POINT PlaceFromLayout(" "}" "DESKTOP_ICON_LAYOUT *CDesktopBrowser::_FindIconLayout(" "}"
           "DESKTOP_ICON_LAYOUT *CDesktopBrowser::_NewIconLayout(" "}"
           "void CDesktopBrowser::_SaveIconLayout(" "}" "void CDesktopBrowser::_ForgetMovedIcons(" "}"
           "void CDesktopBrowser::_NoteIconPlaces(" "}" "static DESKTOP_ICON_MOVE FindIconMove(" "}"
           "void CDesktopBrowser::_MoveIcons(" "}")
set_source_files_properties(t_icon_cells.cpp PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_BINARY_DIR}/desktop_layout_types.h;${CMAKE_CURRENT_BINARY_DIR}/desktop_layout_code.h")
host_c_test(NAME shell32.icon_cells SOURCE t_icon_cells.cpp
    INCLUDES ${CMAKE_CURRENT_BINARY_DIR} ${LIBERNT_HOST_SOURCE_ROOT}/submodules/host-tests/explorer/include ${LIBERNT_HOST_SOURCE_ROOT}/sdk/lib/atl ${LIBERNT_HOST_SOURCE_ROOT}/dll/win32/shell32
    DEFINES _ATL_NO_EXCEPTIONS UNICODE _UNICODE)

host_c_test(NAME shell32.class_creation SOURCE t_class_creation.c SOURCES ../shelllink/guids.c
    INCLUDES ${LIBERNT_HOST_SOURCE_ROOT}/dll/win32/shell32 ${LIBERNT_HOST_SOURCE_ROOT}/dll/win32/shell32/wine
             ${LIBERNT_HOST_SOURCE_ROOT}/sdk/include/wine
    DEFINES _WINSOCKAPI_ _WINSOCK2API_ UNICODE _UNICODE)
