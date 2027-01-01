# Cellular radios

What the driver of a cellular radio offers so that the Phone Service and the Phone app can make calls and send text messages. Windows has no public driver interface for calls, so this one belongs to LiberNT.

## The interface

- The driver registers the device interface `GUID_DEVINTERFACE_CELLRADIO`, defined in `libernt/drivers/cellradio.h`. Its arrival starts the service `PhoneSvc`.
- `RadioOpen` opens the first radio with that interface. No device name is fixed.
- The service runs as `LocalService`, so the security of the device has to give it read and write access.

## Requests

| Request | Meaning |
|---|---|
| `IOCTL_CELLRADIO_GET_STATUS` | Network, SIM card and calls at this moment |
| `IOCTL_CELLRADIO_WAIT` | Ends when the state is another than the one the caller has seen |
| `IOCTL_CELLRADIO_REQUEST` | Dials, answers, ends, sends a message or tones, mutes the microphone. One request of each class at a time |
| `IOCTL_CELLRADIO_READ_MESSAGE` | Takes the oldest message that arrived |

The driver holds received messages only until they are read. The service keeps them until a program has taken them.

The driver mutes the microphone itself and tells in `Muted` whether the other side hears it. It must only report what the hardware has done. When no call is left, it turns the microphone on again.

A structure with another size is refused, so a driver and the service must come from the same version of the header.

## The display at the ear

During a call the service follows a HID sensor of the type human proximity, `HID_USAGE_SENSORS_BIOMETRIC_HUMAN_PROXIMITY`. It reads the field "out of range", the distance, or both. A sensor of the type human presence is not used: it tells that somebody sits in front of the computer.

## Data connections

The data connection is not part of this interface. It is an NDIS mobile broadband adapter, as Windows specifies it.

## Gap

Windows sends text messages through the mobile broadband adapter (`OID_WWAN_SMS_SEND`). The Phone Service cannot use a radio that offers only that.

## Source

`base/services/phonesvc`, with `radio.c` for the requests, and `drivers/bus/qcmodem/cellio.c` as an example of a driver.
