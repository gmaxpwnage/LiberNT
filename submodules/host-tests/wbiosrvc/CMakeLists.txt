# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Windows Biometric Service host regression tests
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME wbiosrvc.store SOURCE t_store.c DEFINES _WINSOCKAPI_ _WINSOCK2API_)
host_c_test(NAME wbiosrvc.core SOURCE t_core.c DEFINES _WINSOCKAPI_ _WINSOCK2API_ INCLUDES ${REACTOS_HOST_SOURCE_ROOT}/base/services/wbiosrvc)
