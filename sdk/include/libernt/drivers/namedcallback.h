/*
 * PROJECT:     LiberNT driver interfaces
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Opens a callback object that drivers share by its name, whichever of them starts first
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

static __inline NTSTATUS
OpenNamedCallback(
    _In_z_ PCWSTR Name,
    _Out_ PCALLBACK_OBJECT *Callback)
{
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING String;

    RtlInitUnicodeString(&String, Name);
    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE | OBJ_PERMANENT, NULL,
                               NULL);
    return ExCreateCallback(Callback, &Attributes, TRUE, TRUE);
}
