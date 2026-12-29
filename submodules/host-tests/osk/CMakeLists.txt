# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     On-Screen Keyboard host tests
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME osk.keys SOURCE t_keys.c DEFINES _WINSOCKAPI_ _WINSOCK2API_)
