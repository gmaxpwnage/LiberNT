# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Sensor and touch screen host regression tests
# COPYRIGHT:   Copyright 2026 LiberNT

host_c_test(NAME sensors.orientation SOURCE t_orientation.c LIBS m)
host_c_test(NAME sensors.brightness SOURCE t_brightness.c)
host_c_test(NAME sensors.reports SOURCE t_reports.c INCLUDES ${REACTOS_HOST_SOURCE_ROOT}/sdk/lib/drivers/hidparser)
host_c_test(NAME sensors.qcmodem_remote_calls SOURCE t_qcmodem_remote_calls.c)
host_c_test(NAME sensors.qcmodem_samples SOURCE t_qcmodem_samples.c)
host_c_test(NAME sensors.touch_reports SOURCE t_touch_reports.c INCLUDES ${REACTOS_HOST_SOURCE_ROOT}/sdk/lib/drivers/hidparser)
