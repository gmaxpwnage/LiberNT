# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Qualcomm cellular network adapter host tests
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME qcomcell.frames SOURCE t_frames.c DEFINES NDIS620_MINIPORT NDIS_MINIPORT_DRIVER NDIS_LEGACY_DRIVER=1)
host_c_test(NAME qcomcell.answers SOURCE t_answers.c DEFINES NDIS620_MINIPORT NDIS_MINIPORT_DRIVER NDIS_LEGACY_DRIVER=1)
