/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The boot volume may have a drive letter whatever its GPT partition type says, other volumes follow the type
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/storage/mountmgr/mountmgr.c"
#include <hostrt.h>
#include <string.h>

PWSTR DatabasePath = L"\\Registry\\Machine\\System\\MountedDevices";
PWSTR OfflinePath = L"\\Registry\\Machine\\System\\MountedDevices\\Offline";

static DEVICE_OBJECT VolumeDevice;
static FILE_OBJECT VolumeFile;
static PARTITION_INFORMATION_EX Partition;

/* Android's type of a partition in the slot that is not active */
static const GUID InactiveSlot = { 0x77036cd4, 0x03d5, 0x42bb, { 0x8e, 0xd1, 0x37, 0xe5, 0xa8, 0x8b, 0xaa, 0x34 } };

NTSTATUS NTAPI IoGetDeviceObjectPointer(PUNICODE_STRING ObjectName, ACCESS_MASK DesiredAccess, PFILE_OBJECT *FileObject,
                                        PDEVICE_OBJECT *DeviceObject)
{
    VolumeFile.DeviceObject = &VolumeDevice;
    *FileObject = &VolumeFile;
    *DeviceObject = &VolumeDevice;
    return STATUS_SUCCESS;
}

PIRP NTAPI IoBuildDeviceIoControlRequest(ULONG IoControlCode, PDEVICE_OBJECT DeviceObject, PVOID InputBuffer,
                                         ULONG InputBufferLength, PVOID OutputBuffer, ULONG OutputBufferLength,
                                         BOOLEAN InternalDeviceIoControl, PKEVENT Event, PIO_STATUS_BLOCK IoStatusBlock)
{
    static UCHAR Buffer[sizeof(IRP) + sizeof(IO_STACK_LOCATION)];
    PIRP Irp = (PIRP)Buffer;

    IoInitializeIrp(Irp, sizeof(Buffer), 1);
    Irp->UserIosb = IoStatusBlock;
    Irp->UserBuffer = OutputBuffer;
    IoGetNextIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode = IoControlCode;
    return Irp;
}

NTSTATUS FASTCALL IofCallDriver(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;

    if (IoGetNextIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode == IOCTL_DISK_GET_PARTITION_INFO_EX)
    {
        memcpy(Irp->UserBuffer, &Partition, sizeof(Partition));
        Status = STATUS_SUCCESS;
    }
    Irp->UserIosb->Status = Status;
    return Status;
}

static BOOLEAN Allowed(const GUID *Type, ULONGLONG Attributes, ULONG Flags)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\HarddiskVolume69");
    BOOLEAN Result = 2;

    memset(&Partition, 0, sizeof(Partition));
    Partition.PartitionStyle = PARTITION_STYLE_GPT;
    Partition.Gpt.PartitionType = *Type;
    Partition.Gpt.Attributes = Attributes;
    VolumeDevice.Flags = Flags;
    HOST_CHECK(NT_SUCCESS(QueryDeviceInformation(&Name, NULL, NULL, NULL, &Result, NULL, NULL, NULL)));
    return Result;
}

int main(void)
{
    HOST_CHECK(Allowed(&MountMgrBasicDataPartitionGuid, 0, 0) == TRUE);
    HOST_CHECK(Allowed(&InactiveSlot, 0, 0) == FALSE);
    HOST_CHECK(Allowed(&MountMgrEfiSystemPartitionGuid, 0, 0) == FALSE);
    HOST_CHECK(Allowed(&MountMgrBasicDataPartitionGuid, MountMgrGptNoDriveLetterAttribute, 0) == FALSE);

    HOST_CHECK(Allowed(&InactiveSlot, 0, DO_SYSTEM_BOOT_PARTITION) == TRUE);
    HOST_CHECK(Allowed(&MountMgrBasicDataPartitionGuid, MountMgrGptNoDriveLetterAttribute, DO_SYSTEM_BOOT_PARTITION) == TRUE);
    return HOST_CHECK_DONE();
}
