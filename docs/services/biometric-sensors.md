# Fingerprint sensors

What a fingerprint sensor needs so that sign-in, Settings and programs can use it. Nothing in the service knows a particular sensor.

## The driver

The driver offers the device interface `GUID_DEVINTERFACE_BIOMETRIC_READER` and answers the requests of `winbio_ioctl.h`, as Microsoft describes them for the Windows Biometric Driver Interface. The arrival of the interface starts the service `WbioSrvc`.

## The adapters

The service never talks to the driver itself. It loads three adapters from `System32\WinBioPlugIns` and calls them through the tables in `winbio_adapter.h`:

| Adapter | Task | Built in |
|---|---|---|
| Sensor | Captures a sample | `WinBioSensorAdapter.dll`, for every driver that follows the interface |
| Engine | Compares and enrolls fingers | None. Each sensor or its vendor brings one |
| Storage | Keeps the fingers of the accounts | `WinBioStorageAdapter.dll`, one file for each database |

A sensor that compares fingers itself needs an engine adapter as well. It translates between the numbers on the chip and the records of the storage adapter. `drivers/biometrics/qcomfp/engine` is an example.

## What the INF writes

In the hardware key of the device, under `WinBio\Configurations\0`:

- `SensorAdapterBinary`, `EngineAdapterBinary` and `StorageAdapterBinary`: file names without a path.
- `SensorMode`: 1 for basic, 2 for advanced.
- `SystemSensor`: 1. A sensor without it is left alone.
- `DatabaseId`: the GUID of the database.

Under `HKLM\SYSTEM\CurrentControlSet\Services\WbioSrvc\Databases\{GUID}`: `BiometricType`, `Attributes`, `Format`, `InitialSize`, `AutoCreate`, `AutoName`, `FilePath` and `ConnectionString`. With `AutoName` the file is `System32\WinBioDatabase\<GUID>.DAT`.

## Who may sign in

- The service gives each enrolled finger a random mark, the payload of `CommitEnrollment`. The engine returns it with each match.
- The right to sign in belongs to the account, the finger and the mark together. A finger that is enrolled again has a new mark, so the password is needed once more.
- `StoreTakeTrust` compares the database of the sensor with `accounts.dat` when the sensor is opened. A finger whose mark is not in both cannot sign in.

## Gaps

- One sensor is used at a time, the first that can be opened. Private pools do not exist.
- The signatures of the adapters are not checked.
- The built-in storage adapter does not encrypt its file. Only the system account can read it.
- Adapters get version 3.1 of the framework interface.

## Source

`sensor.c` finds and opens the sensor, `pipeline.c` calls the adapters in order, and `core.c` decides who gets a touch, all in `base/services/wbiosrvc`. The host test `wbiosrvc.adapters` runs two unrelated sensors through this code.
