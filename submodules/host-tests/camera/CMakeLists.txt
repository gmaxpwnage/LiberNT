# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Camera app host tests
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME camera.shot SOURCE t_shot.c)
host_c_test(NAME camera.point SOURCE t_point.c)
host_c_test(NAME camera.turn SOURCE t_turn.c)
host_c_test(NAME camera.layout SOURCE t_layout.c DEFINES _WINSOCKAPI_ _WINSOCK2API_)
host_c_test(NAME camera.list SOURCE t_list.c)
