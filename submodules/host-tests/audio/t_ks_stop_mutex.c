/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A driver can take the device mutex, which is not recursive, in its stop and removal routines
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/streaming/ks/device.c"
#include <hostrt.h>

static KSAV_DEVICE Device;
static ULONG Held, Calls;

VOID FASTCALL ExAcquireFastMutexUnsafe(PFAST_MUTEX Mutex)
{
    HOST_CHECK(Mutex == &Device.Mutex);
    if (Held++ != 0)
        HostFail("the device mutex is taken twice");
    Mutex->Owner = KeGetCurrentThread();
}

VOID FASTCALL ExReleaseFastMutexUnsafe(PFAST_MUTEX Mutex)
{
    HOST_CHECK(Mutex == &Device.Mutex && Held == 1);
    Mutex->Owner = NULL;
    Held--;
}

static VOID NTAPI Gone(PKSDEVICE Public, PIRP Irp)
{
    HOST_CHECK(Public == &Device.Public && Irp == NULL);
    KsAcquireDevice(Public);
    Calls++;
    KsReleaseDevice(Public);
}

int main(void)
{
    Device.Object.Signature = KSAV_OBJECT_SIGNATURE;
    Device.Object.Type = KsObjectTypeDevice;
    InitializeListHead(&Device.Object.Children);
    InitializeListHead(&Device.Creates);
    KeInitializeEvent(&Device.StartDone, NotificationEvent, TRUE);
    Device.Public.Started = TRUE;
    KspStopDevice(&Device, NULL, Gone);
    HOST_CHECK(Calls == 1 && Held == 0 && !Device.Public.Started);
    KspStopDevice(&Device, NULL, NULL);
    HOST_CHECK(Calls == 1 && Held == 0);
    return HOST_CHECK_DONE();
}
