# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Qualcomm integrated Wi-Fi miniport host tests
# COPYRIGHT:   Copyright 2026 LiberNT

set(QCOMWLAN_DEFINES NDIS620_MINIPORT NDIS_MINIPORT_DRIVER NDIS_LEGACY_DRIVER=1)
host_c_test(NAME qcomwlan.networks SOURCE t_networks.c DEFINES ${QCOMWLAN_DEFINES})
host_c_test(NAME qcomwlan.link SOURCE t_link.c DEFINES ${QCOMWLAN_DEFINES})
host_c_test(NAME qcomwlan.connection SOURCE t_connection.c DEFINES ${QCOMWLAN_DEFINES})
