/*
 * PROJECT:     LiberNT Display Driver Model
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Private full-WDDM shadow-scanout extension
 * COPYRIGHT:   Copyright 2026 LiberNT Contributors
 */

#pragma once

#include <dispmprt.h>

/*
 * Full WDDM and KMDOD intentionally use different Windows initialization
 * tables.  A full miniport therefore cannot publish
 * DxgkDdiPresentDisplayOnly in DRIVER_INITIALIZATION_DATA.  ReactOS queries
 * this optional interface through the standard DxgkDdiQueryInterface slot
 * when its compatibility CDD needs to publish the CPU-mapped shadow surface.
 * The Windows callback-table layout remains byte-for-byte unchanged.
 */
#define RXGK_SHADOW_PRESENT_INTERFACE_VERSION_1 1

#define RXGK_SHADOW_PRESENT_INTERFACE_GUID_INIT \
    { 0x4f6371cf, 0x9890, 0x480b, \
      { 0xbd, 0x97, 0x2d, 0x8b, 0x6f, 0x82, 0x5e, 0xa2 } }

typedef
NTSTATUS
(APIENTRY *PRXGKDDI_PRESENT_SHADOW)(
    _In_ PVOID Context,
    _In_ const DXGKARG_PRESENT_DISPLAYONLY *Present);

typedef struct _RXGK_SHADOW_PRESENT_INTERFACE
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;
    PRXGKDDI_PRESENT_SHADOW Present;
} RXGK_SHADOW_PRESENT_INTERFACE, *PRXGK_SHADOW_PRESENT_INTERFACE;

#ifdef _WIN64
C_ASSERT(sizeof(RXGK_SHADOW_PRESENT_INTERFACE) == 0x28);
#else
C_ASSERT(sizeof(RXGK_SHADOW_PRESENT_INTERFACE) == 0x14);
#endif

/*
 * A miniport with this interface can scan out frames that the compositor has
 * already turned for a rotated path. Such a frame has the size of the target.
 * NextFlipTurned announces that the next DxgkDdiSetVidPnSourceAddress of the
 * source is one, turned for Rotation. Other surfaces still have the size of
 * the source mode, and the miniport turns them.
 */
#define RXGK_TURNED_FLIP_INTERFACE_VERSION_1 1

#define RXGK_TURNED_FLIP_INTERFACE_GUID_INIT \
    { 0x2b0a5f1c, 0x64d7, 0x4e0e, \
      { 0x9a, 0x3b, 0x71, 0xc4, 0x5d, 0x18, 0xe6, 0x2f } }

typedef
NTSTATUS
(APIENTRY *PRXGKDDI_NEXT_FLIP_TURNED)(
    _In_ PVOID Context,
    _In_ D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId,
    _In_ D3DDDI_ROTATION Rotation);

typedef struct _RXGK_TURNED_FLIP_INTERFACE
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;
    PRXGKDDI_NEXT_FLIP_TURNED NextFlipTurned;
} RXGK_TURNED_FLIP_INTERFACE, *PRXGK_TURNED_FLIP_INTERFACE;
