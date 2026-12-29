/*
 * PROJECT:     LiberNT Qualcomm Flash Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     State of the LED and of those who use it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <ntddk.h>
#include <windef.h>
#include <libernt/drivers/fdtdrv.h>
#include <libernt/drivers/qcomspmi.h>
#include <libernt/drivers/qcomflash.h>
#include <lamp.h>

#define FLASH_CHANNELS              3

typedef struct _FLASH_LED
{
    QCOM_SPMI_BLOCK Block;
    /* One bit for each channel that feeds the LED */
    UCHAR Channels;
    /* Current of one channel at full light, as the register takes it */
    UCHAR TopCode;
    BOOLEAN Lit;
} FLASH_LED, *PFLASH_LED;

typedef struct _FLASH_STATE
{
    /* Protects everything below */
    FAST_MUTEX Lock;
    FLASH_LED Led;
    /* The files that have the flash; the camera goes before the flashlight */
    PVOID Lamp;
    PVOID Camera;
    /* What the flashlight program asked for */
    BOOLEAN Emitting;
    UCHAR Percent;
} FLASH_STATE, *PFLASH_STATE;

/* led.c */
NTSTATUS FlashLedDescribe(_In_ const FDT_DRIVER_TREE *Tree, _Out_ PFLASH_LED Led, _Out_ PULONG Block);
NTSTATUS FlashLedPrepare(_Inout_ PFLASH_LED Led);
NTSTATUS FlashLedOn(_Inout_ PFLASH_LED Led, _In_range_(0, 100) UCHAR Percent);
NTSTATUS FlashLedOff(_Inout_ PFLASH_LED Led);

/* lamp.c */
VOID FlashInitialize(_Out_ PFLASH_STATE State);
NTSTATUS FlashPowerUp(_Inout_ PFLASH_STATE State);
VOID FlashPowerDown(_Inout_ PFLASH_STATE State);
NTSTATUS FlashOpenLamp(_Inout_ PFLASH_STATE State, _In_ PVOID File);
VOID FlashCloseLamp(_Inout_ PFLASH_STATE State, _In_ PVOID File);
NTSTATUS FlashOpenCamera(_Inout_ PFLASH_STATE State, _In_ PVOID File);
VOID FlashCloseCamera(_Inout_ PFLASH_STATE State, _In_ PVOID File);
NTSTATUS FlashSetTorch(_Inout_ PFLASH_STATE State, _In_ PVOID File, _In_ const QCOM_FLASH_TORCH *Torch);
NTSTATUS FlashLampControl(_Inout_ PFLASH_STATE State, _In_ PVOID File, _In_ ULONG Code, _Inout_opt_ PVOID Buffer,
                          _In_ size_t InputLength, _In_ size_t OutputLength, _Out_ PULONG_PTR Information);

/* The part that embeds this code: tells the flashlight program, with the lock held */
VOID FlashNotify(_In_ PFLASH_STATE State, _In_ const GUID *Event);
