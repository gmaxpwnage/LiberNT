/*
 * PROJECT:     LiberNT Qualcomm display driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Panel behind the first display serial interface
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

typedef struct _QCOM_PANEL QCOM_PANEL, *PQCOM_PANEL;

/* NULL if the tree names no known panel, or if the panel does not answer */
PQCOM_PANEL
QcomPanelOpen(
    _In_ PFDT_DRIVER_TREE Tree);

VOID
QcomPanelClose(
    _In_ PQCOM_PANEL Panel);

NTSTATUS
QcomPanelQueryInterface(
    _In_ PQCOM_PANEL Panel,
    _Inout_ PQUERY_INTERFACE QueryInterface);
