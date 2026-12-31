/*
 * PROJECT:     LiberNT DDK
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows biometric driver interface
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <winbio_types.h>

#ifdef __cplusplus
extern "C" {
#endif

DEFINE_GUID(GUID_DEVINTERFACE_BIOMETRIC_READER, 0xe2b5183a, 0x99ea, 0x4cc3, 0xad, 0x6b, 0x80, 0xca, 0x8d, 0x71, 0x5b, 0x80);

#define BIO_CTL_CODE(code)                  CTL_CODE(FILE_DEVICE_BIOMETRIC, (code), METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_BIOMETRIC_VENDOR              CTL_CODE(FILE_DEVICE_BIOMETRIC, 0x800, 0, 0)
#define IOCTL_BIOMETRIC_GET_ATTRIBUTES      BIO_CTL_CODE(0x001)
#define IOCTL_BIOMETRIC_RESET               BIO_CTL_CODE(0x002)
#define IOCTL_BIOMETRIC_CALIBRATE           BIO_CTL_CODE(0x003)
#define IOCTL_BIOMETRIC_GET_SENSOR_STATUS   BIO_CTL_CODE(0x004)
#define IOCTL_BIOMETRIC_CAPTURE_DATA        BIO_CTL_CODE(0x005)

#define WINBIO_WBDI_MAJOR_VERSION           1
#define WINBIO_WBDI_MINOR_VERSION           0

typedef struct _WINBIO_SENSOR_ATTRIBUTES
{
    ULONG PayloadSize;
    HRESULT WinBioHresult;
    WINBIO_VERSION WinBioVersion;
    ULONG SensorType;
    ULONG SensorSubType;
    ULONG Capabilities;
    WINBIO_STRING ManufacturerName;
    WINBIO_STRING ModelName;
    WINBIO_STRING SerialNumber;
    WINBIO_VERSION FirmwareVersion;
    ULONG SupportedFormatEntries;
    WINBIO_REGISTERED_FORMAT SupportedFormat[1];
} WINBIO_SENSOR_ATTRIBUTES, *PWINBIO_SENSOR_ATTRIBUTES;

typedef struct _WINBIO_BLANK_PAYLOAD
{
    ULONG PayloadSize;
    HRESULT WinBioHresult;
} WINBIO_BLANK_PAYLOAD, *PWINBIO_BLANK_PAYLOAD;

typedef struct _WINBIO_DIAGNOSTICS
{
    ULONG PayloadSize;
    HRESULT WinBioHresult;
    ULONG SensorStatus;
    WINBIO_DATA VendorDiagnostics;
} WINBIO_DIAGNOSTICS, *PWINBIO_DIAGNOSTICS;

typedef struct _WINBIO_CALIBRATION_INFO
{
    ULONG PayloadSize;
    HRESULT WinBioHresult;
    WINBIO_DATA CalibrationData;
} WINBIO_CALIBRATION_INFO, *PWINBIO_CALIBRATION_INFO;

typedef struct _WINBIO_CAPTURE_PARAMETERS
{
    ULONG PayloadSize;
    UCHAR Purpose;
    WINBIO_REGISTERED_FORMAT Format;
    GUID VendorFormat;
    UCHAR Flags;
} WINBIO_CAPTURE_PARAMETERS, *PWINBIO_CAPTURE_PARAMETERS;

typedef struct _WINBIO_CAPTURE_DATA
{
    ULONG PayloadSize;
    HRESULT WinBioHresult;
    ULONG SensorStatus;
    ULONG RejectDetail;
    WINBIO_DATA CaptureData;
} WINBIO_CAPTURE_DATA, *PWINBIO_CAPTURE_DATA;

#ifdef __cplusplus
}
#endif
