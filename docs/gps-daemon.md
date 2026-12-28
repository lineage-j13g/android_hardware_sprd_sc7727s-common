# Messages between Android's GPS library and `gpsd`

## Connection

Two named pipes in `/data/system/gps/`, made by whoever comes first:

* `.gps.interface.pipe.to_gpsd`
* `.gps.interface.pipe.to_jni` (from gpsd)

Both sides open `to_gpsd` first and wait there for each other, then `to_jni`. The library sends message 0 as the first one. If one side goes away, the other closes its ends and starts over; `gpsd` then knows nothing of what was set before.

## Pieces

Everything is little endian. Each piece fills a multiple of 8 bytes, with zeros behind it.

A message is: length of all of it (32 bits), for whom (`int32`), number (`int32`), content.

| Piece | Marker before it | Data |
|---|---|---|
| int | 0x5245ff02 | 64 bits |
| int32 | 0x5245ff03 | 32 bits |
| int16 | 0x5245ff04 | 16 bits |
| bool | 0x5245ff05 | 8 bits |
| pointer | 0x5245ff06 | 32 bits |
| double | 0x5245ff07 | 64 bits |
| float | 0x5245ff08 | 32 bits |
| text | 0x5245ff09 | size with the closing zero (0 = no text), then the text |
| bytes | none | size, then the bytes |

For whom: 0 = gpsd, 1 = the library, 2 = gpsd, Samsung's additions, 3 = the library, Samsung's additions.

## To gpsd (0)

| | | Content |
|---|---|---|
| 0 | init | |
| 1, 2, 3 | start, stop, cleanup | |
| 4 | time | bytes: time in ms since 1970 (8), bytes: when that was, in ms since the start (8), int: uncertainty in ms |
| 5 | place | double latitude, double longitude, float accuracy in m |
| 7 | forget | bytes: flags (2). Samsung uses its message 27 instead |
| 8 | mode | five times bytes (4): mode, recurrence, interval, accuracy, time |
| 9 | XTRA data | int size, bytes |
| 10, 11, 12 | data connection open, closed, failed | 10: text with the name of the access point |
| 13 | SUPL server | bytes: type (2), text host, int port |
| 14 | answer to a request from the network | int id, int answer |
| 15 | cell | bytes (16): type, 0, type, mcc, mnc, lac (2 bytes each), cell (4); bytes (4): 16 |
| 16 | subscriber | bytes: type (2), text |
| 17 | network request came | bytes: size (4), bytes |
| 18 | network state | int connected, int type, int roaming, text |
| 19 | network available | int, text |
| 20 to 23 | areas (geofences): add, pause, resume, remove | not used by us |

## To the library (1)

The structures are those of Android's `gps.h` for 32 bits.

| | | Content |
|---|---|---|
| 0x100 | position | bytes: `GpsLocation` (0x38) |
| 0x101 | status | bytes: `GpsStatus` (8) |
| 0x102 | satellites | bytes: `GpsSvStatus` (0x294) |
| 0x103 | NMEA | bytes: time (8), int length, bytes |
| 0x104 | capabilities | bytes: flags (4) |
| 0x107, 0x108 | wants the time, wants XTRA data | |
| 0x109 | wants or frees a data connection | bytes: size (4), type (2), status (2), address (4) |
| 0x10a | request from the network | bytes: `GpsNiNotification` (0x1120) |
| 0x10b, 0x10c | wants the subscriber, the cell | bytes: flags (4) |
| 0x10d to 0x112 | areas | not used by us |

## Samsung's additions (2 and 3)

Content: int -1, int -1 (a session; -1 = no answer wanted), pointer 0, bytes: size (4), and if it is not 0, bytes.

| To gpsd | | |
|---|---|---|
| 25 | SUPL server | type (2), host (256), at 0x104 port (4), secure (4) |
| 26 | network request came | the message |
| 27 | forget | flags (2) |
| 31 | answer to a request from the network | answer (4) |
| 32 | mode | mode (4) |
| 43 | cell | 0x2500 bytes, then the same message empty. See `setRefLocation()` |

| To the library | | |
|---|---|---|
| 0x0f, 0x11 | wants the network state, the time | |
| 0x10 | satellites | 0xb08 bytes: count at 0x2c, from 0x30 on 20 bytes each: system at 2, number at 3, strength at 8 (2 bytes) |
| 0x12, 0x13 | network request | |
| 0x21, 0x22 | stay awake, may sleep | |
| 0x2a | wants the cell | |
| others | Samsung's factory tests | |

Systems: 0 = GPS, 1 = SBAS, 2 = GLONASS, 3 = QZSS, 5 = BeiDou. Message 0x102 has the wrong numbers for satellites that are not GPS, so the library takes them from 0x10 if it is not older than 0.9 s.

## What the open library does differently

* `GpsSvStatus` reaches Android as Android 9 defines it. The closed one used a structure of Samsung's with other sizes, so Android 9 would read wrong satellites from it.
* After a restart of `gpsd` it sends server, mode and start again.
* It answers when `gpsd` asks for the network state.
* No areas and no factory tests.

## Tests

`tests/gps/compare.py`: 52 calls and messages, 49 of them exactly as the closed library does it, and the other three are the differences above and unused bytes. `tests/gps/fuzz.py`: damaged messages. Android 9 in the emulator with the real `gpsd`: connects, sets the mode, starts, and comes back after `gpsd` was killed. Positions need the phone and the sky.
