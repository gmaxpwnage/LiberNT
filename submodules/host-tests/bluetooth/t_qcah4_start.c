/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The firmware download must not hold up Plug and Play
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#undef NDEBUG
#include <assert.h>
#include <stddef.h>
#define ASSERT assert
#define VOID void
#define NTAPI
#define FALSE 0
#define TRUE 1
#define NT_SUCCESS(x) ((x) >= 0)
#define STATUS_SUCCESS 0
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define DPRINT1(...) ((void)0)
#define WdfDeviceFailedNoRestart 2
typedef int NTSTATUS, WDF_POWER_DEVICE_STATE;
typedef void *WDFDEVICE, *WDFWORKITEM;
typedef struct { WDFDEVICE Child; WDFWORKITEM Opener; } QCA_DEVICE;
static QCA_DEVICE Dev;
static int Queued, Opens, Closes, Radios, Failures, IsOpen, OpenStatus, RadioStatus;

#define QcaDevice(d) ((QCA_DEVICE *)(d))
#define WdfWorkItemGetParentObject(w) ((WDFDEVICE)(w))
#define WdfWorkItemEnqueue(w) ((void)(w), ++Queued)
#define WdfDeviceSetFailed(d, a) ((void)(d), (void)(a), ++Failures)

static NTSTATUS QcaOpen(QCA_DEVICE *Device)
{
    assert(Device == &Dev && !IsOpen);
    ++Opens;
    IsOpen = NT_SUCCESS(OpenStatus);
    return OpenStatus;
}

static NTSTATUS QcaClose(QCA_DEVICE *Device)
{
    assert(Device == &Dev && !Queued);
    ++Closes;
    IsOpen = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS QcaCreateRadio(WDFDEVICE Device)
{
    assert(Device == &Dev && IsOpen && !Dev.Child);
    ++Radios;
    if (NT_SUCCESS(RadioStatus))
        Dev.Child = &Radios;
    return RadioStatus;
}

static void Run(void);
#define WdfWorkItemFlush(w) ((void)(w), Run())
#include "qcah4_start.h"

static void Run(void)
{
    if (Queued)
    {
        Queued = 0;
        QcaOpenLater(&Dev);
    }
}

int main(void)
{
    Dev.Opener = &Dev;

    /* The first start returns before the radio has its firmware */
    assert(QcaStart(&Dev, 0) == STATUS_SUCCESS);
    assert(!Opens && !Radios && Queued == 1);
    Run();
    assert(Opens == 1 && Radios == 1 && Dev.Child && IsOpen && !Failures);

    /* The radio device starts right after its parent then, so the parent has to be ready */
    assert(QcaStop(&Dev, 0) == STATUS_SUCCESS && !IsOpen && Closes == 1);
    assert(QcaStart(&Dev, 0) == STATUS_SUCCESS && Opens == 2 && !Queued && Radios == 1 && IsOpen);
    assert(QcaStop(&Dev, 0) == STATUS_SUCCESS && !IsOpen);

    /* A stop waits for a download that still runs */
    Dev.Child = NULL;
    assert(QcaStart(&Dev, 0) == STATUS_SUCCESS && Queued == 1);
    assert(QcaStop(&Dev, 0) == STATUS_SUCCESS && !Queued && !IsOpen);

    /* Failures are reported, and leave nothing open */
    Dev.Child = NULL;
    OpenStatus = -1;
    assert(QcaStart(&Dev, 0) == STATUS_SUCCESS);
    Run();
    assert(Failures == 1 && !Dev.Child && !IsOpen);
    OpenStatus = 0;
    RadioStatus = -1;
    assert(QcaStart(&Dev, 0) == STATUS_SUCCESS);
    Run();
    assert(Failures == 2 && !Dev.Child && !IsOpen);
    return 0;
}
