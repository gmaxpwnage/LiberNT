/*
 * PROJECT:     LiberNT driver interfaces
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     System memory that a renderer of its own uses beside the allocations of the display driver
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* dxgkrnl asks the display driver with DxgkDdiQueryInterface. InterfaceSpecificData is the process (PEPROCESS), and the
 * answer is the structure alone: nothing is referenced */
static const GUID DXGK_RENDERER_MEMORY_GUID =
    { 0xe839148c, 0xf636, 0x41ca, { 0x92, 0xfb, 0xf8, 0x45, 0xd6, 0xbf, 0x56, 0xbe } };
#define DXGK_RENDERER_MEMORY_VERSION 1

typedef struct _DXGK_RENDERER_MEMORY
{
    /* So much of the driver's segments is ordinary memory that nobody set aside for graphics */
    ULONG64 Shared;
    /* What the process uses of it */
    ULONG64 Usage;
} DXGK_RENDERER_MEMORY, *PDXGK_RENDERER_MEMORY;

/* A display driver asks the driver of the renderer with this callback, at IRQL <= APC_LEVEL. Argument1 is the question,
 * and the renderer adds the memory of the process to Usage */
#define RENDERER_MEMORY_CALLBACK L"\\Callback\\LiberNTRendererMemory"

typedef struct _RENDERER_MEMORY_QUESTION
{
    PEPROCESS Process;
    ULONG64 Usage;
} RENDERER_MEMORY_QUESTION, *PRENDERER_MEMORY_QUESTION;
