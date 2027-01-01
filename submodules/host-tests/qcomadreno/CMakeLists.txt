# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Host regression tests of the Adreno graphics driver
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME qcomadreno.memory SOURCE t_memory.c)
host_c_test(NAME qcomadreno.protect SOURCE t_protect.c)
host_c_test(NAME qcomadreno.queue SOURCE t_queue.c)
host_c_test(NAME qcomadreno.clock SOURCE t_clock.c)
host_c_test(NAME qcomadreno.import SOURCE t_import.c)
host_c_test(NAME qcomadreno.power SOURCE t_power.c)
host_c_test(NAME qcomadreno.manager SOURCE t_manager.c)
