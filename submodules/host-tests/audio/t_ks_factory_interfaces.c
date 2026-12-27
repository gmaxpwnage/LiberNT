/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Every interface of a filter factory is switched on and off, whatever its memory held before
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/streaming/ks/factory.c"
#include <hostrt.h>

static const GUID Categories[3] = { { 1 }, { 2 }, { 3 } };
static KSAV_DEVICE Device;
static UCHAR Leftover;
static ULONG Registered, On, Off;

PVOID NTAPI ExAllocatePoolWithTag(POOL_TYPE Type, SIZE_T Size, ULONG Tag)
{
    PVOID Block = malloc(Size);

    if (!Block)
        HostFail("no memory");
    memset(Block, Leftover, Size);
    HostPoolAllocations++;
    return Block;
}

NTSTATUS NTAPI IoRegisterDeviceInterface(PDEVICE_OBJECT Object, const GUID *Class, PUNICODE_STRING Reference, PUNICODE_STRING Link)
{
    HOST_CHECK(IsEqualGUID(Class, &Categories[Registered]));
    Registered++;
    Link->Length = sizeof(WCHAR);
    Link->MaximumLength = 2 * sizeof(WCHAR);
    Link->Buffer = ExAllocatePoolWithTag(PagedPool, Link->MaximumLength, 'tseT');
    Link->Buffer[0] = (WCHAR)Registered;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoSetDeviceInterfaceState(PUNICODE_STRING Link, BOOLEAN Enable)
{
    ULONG Bit = 1 << Link->Buffer[0];

    if (Enable)
        On |= Bit;
    else
        Off |= Bit;
    return STATUS_SUCCESS;
}

int main(void)
{
    static const UCHAR Leftovers[] = { 0, 1, 0xa5 };
    static KSFILTER_DESCRIPTOR Descriptor;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"rear");
    PKSAV_INTERFACE Interface;
    KSAV_FACTORY Factory;
    ULONG Index;

    Descriptor.CategoriesCount = RTL_NUMBER_OF(Categories);
    Descriptor.Categories = Categories;
    for (Index = 0; Index < 2 * RTL_NUMBER_OF(Leftovers); ++Index)
    {
        Leftover = Leftovers[Index / 2];
        Registered = On = Off = 0;
        RtlZeroMemory(&Factory, sizeof(Factory));
        InitializeListHead(&Factory.Interfaces);
        Factory.Object.Device = &Device;
        Factory.Public.FilterDescriptor = &Descriptor;
        HOST_CHECK(KspRegisterInterfaces(&Factory, &Name) == STATUS_SUCCESS && Registered == 3);

        /* A device that never started has nothing to switch off */
        if (Index % 2)
        {
            HOST_CHECK(KspSetInterfaces(&Factory, FALSE) == STATUS_SUCCESS);
            HOST_CHECK_MSG(Off == 0, "leftover %u, off %x", Leftover, Off);
            Off = 0;
        }
        HOST_CHECK(KspSetInterfaces(&Factory, TRUE) == STATUS_SUCCESS);
        HOST_CHECK_MSG(On == 0xe, "leftover %u, on %x", Leftover, On);
        On = 0;
        HOST_CHECK(KspSetInterfaces(&Factory, TRUE) == STATUS_SUCCESS && On == 0);
        HOST_CHECK(KspSetInterfaces(&Factory, FALSE) == STATUS_SUCCESS && Off == 0xe);

        while (!IsListEmpty(&Factory.Interfaces))
        {
            Interface = CONTAINING_RECORD(RemoveHeadList(&Factory.Interfaces), KSAV_INTERFACE, ListEntry);
            ExFreePool(Interface->Link.Buffer);
            ExFreePool(Interface);
        }
    }
    HOST_CHECK(HostPoolAllocations == HostPoolFrees);
    return HOST_CHECK_DONE();
}
