# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Phone host regression tests
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME phone.pdu SOURCE t_pdu.c DEFINES _WINSOCKAPI_ _WINSOCK2API_)
host_c_test(NAME phone.tones SOURCE t_tones.c)
host_c_test(NAME phone.wait SOURCE t_wait.c)
