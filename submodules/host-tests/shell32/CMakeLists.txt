#[=[
PROJECT:     LiberNT host tests
LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
PURPOSE:     Build the shell32 host tests
COPYRIGHT:   Copyright 2026 LiberNT
]=]

enable_language(CXX)

# winsock2.h declares these itself; the C library of the host must not
host_c_test(NAME shell32.icon_lock SOURCE t_icon_lock.cpp
    INCLUDES ${REACTOS_HOST_SOURCE_ROOT}/submodules/host-tests/explorer/include ${REACTOS_HOST_SOURCE_ROOT}/sdk/lib/atl ${REACTOS_HOST_SOURCE_ROOT}/dll/win32/shell32
    DEFINES _ATL_NO_EXCEPTIONS UNICODE _UNICODE __u_char_defined _SYS_SELECT_H __timeval_defined
    OPTIONS -fno-access-control)

host_c_test(NAME shell32.background_icons SOURCE t_background_icons.cpp
    INCLUDES ${REACTOS_HOST_SOURCE_ROOT}/submodules/host-tests/explorer/include ${REACTOS_HOST_SOURCE_ROOT}/sdk/lib/atl ${REACTOS_HOST_SOURCE_ROOT}/dll/win32/shell32
    DEFINES _ATL_NO_EXCEPTIONS UNICODE _UNICODE __u_char_defined _SYS_SELECT_H __timeval_defined)

set(Desktop ${REACTOS_HOST_SOURCE_ROOT}/dll/win32/shell32/shelldesktop/CDesktopBrowser.cpp)
host_extract(${CMAKE_CURRENT_BINARY_DIR}/desktop_layout_types.h SOURCE ${Desktop}
    BLOCKS "/* The work areas of the monitors" "} DESKTOP_ICON_LAYOUT")
host_extract(${CMAKE_CURRENT_BINARY_DIR}/desktop_layout_code.h SOURCE ${Desktop}
    BLOCKS "static UINT FindMonitor(" "}" "static BOOL SameMonitors(" "}" "static BOOL SameSizes(" "}" "static INT FindIcon(" "}"
           "static POINT PlaceFromLayout(" "}" "DESKTOP_ICON_LAYOUT *CDesktopBrowser::_FindIconLayout(" "}"
           "void CDesktopBrowser::_SaveIconLayout(" "}" "void CDesktopBrowser::_ForgetMovedIcons(" "}"
           "void CDesktopBrowser::_NoteIconPlaces(" "}" "void CDesktopBrowser::_MoveIcons(" "}")
set_source_files_properties(t_icon_cells.cpp PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_BINARY_DIR}/desktop_layout_types.h;${CMAKE_CURRENT_BINARY_DIR}/desktop_layout_code.h")
host_c_test(NAME shell32.icon_cells SOURCE t_icon_cells.cpp
    INCLUDES ${CMAKE_CURRENT_BINARY_DIR} ${REACTOS_HOST_SOURCE_ROOT}/submodules/host-tests/explorer/include ${REACTOS_HOST_SOURCE_ROOT}/sdk/lib/atl ${REACTOS_HOST_SOURCE_ROOT}/dll/win32/shell32
    DEFINES _ATL_NO_EXCEPTIONS UNICODE _UNICODE __u_char_defined _SYS_SELECT_H __timeval_defined)
