/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The storage adapter beside other adapters in one program
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#define DllMain StorageAdapterMain
#include "../../../dll/win32/winbiostorageadapter/adapter.c"
