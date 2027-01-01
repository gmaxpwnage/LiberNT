# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Phone host regression tests
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME phone.pdu SOURCE t_pdu.c DEFINES _WINSOCKAPI_ _WINSOCK2API_)
host_c_test(NAME phone.status SOURCE t_status.c DEFINES _WINSOCKAPI_ _WINSOCK2API_ INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/stubs)
host_c_test(NAME phone.history SOURCE t_history.c DEFINES _WINSOCKAPI_ _WINSOCK2API_)
host_c_test(NAME phone.layout SOURCE t_layout.c DEFINES _WINSOCKAPI_ _WINSOCK2API_)
host_c_test(NAME phone.mute SOURCE t_mute.c)
host_c_test(NAME phone.hangup SOURCE t_hangup.c DEFINES _WINSOCKAPI_ _WINSOCK2API_)
host_c_test(NAME phone.toast SOURCE t_toast.c DEFINES _WINSOCKAPI_ _WINSOCK2API_)
host_c_test(NAME phone.store SOURCE t_store.c DEFINES _WINSOCKAPI_ _WINSOCK2API_ INCLUDES ${LIBERNT_HOST_SOURCE_ROOT}/base/applications/phone)
host_c_test(NAME phone.tones SOURCE t_tones.c)
host_c_test(NAME phone.wait SOURCE t_wait.c)
host_c_test(NAME phone.ear SOURCE t_ear.c)
host_c_test(NAME phone.radio SOURCE t_radio.c DEFINES _WINSOCKAPI_ _WINSOCK2API_)
