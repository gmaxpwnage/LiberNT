/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The sensor adapter beside other adapters in one program
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#define DllMain SensorAdapterMain
#include "../../../dll/win32/winbiosensoradapter/adapter.c"
