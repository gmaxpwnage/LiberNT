# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     WinRT cryptography host regression tests
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME cryptowinrt.publickey SOURCE t_publickey.c DEFINES _WINSOCKAPI_ _WINSOCK2API_)
