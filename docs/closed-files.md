# Closed files: gone and left

## Gone

| Closed file | By | What does it now |
|---|---|---|
| `libomx_avcdec_hw_sprd.so` | Spreadtrum | `omx/avc/`, H.264 on the codec chip |
| `libomx_avcenc_hw_sprd.so` | Spreadtrum | `omx/avc/Encoder`, H.264 encoding on the codec chip; but for the chip's own program, see below |
| `gps.default.so` | Broadcom, Samsung | `gps/hal/`, module `gps.sc8830` |
| `libsprd_agps_agent.so` | Spreadtrum | `gps/agps/`, same name, because `gpsd` asks for it |
| settings of the front camera's sensor | SiliconFile, Samsung | `camera/sensors/sr200pc20.txt`, after a list that Samsung published under the GPL |
| program for the processor in the back camera's sensor | SiliconFile, Samsung | `camera/sensors/sr541_patch.c` |

Our versions are new code. Nothing of the old files is in them, neither parts of the program nor translated listings; what was taken over are facts: numbers of registers and messages, their order, and tables from public standards. The front camera's list is the exception: it is Samsung's GPL list, with the values of this platform.

## Left

They are in the phone's vendor tree (`android_vendor_samsung_j13g`).

| File | Runs on | Why it stays |
|---|---|---|
| `gpsd` | main processor | see below |
| `brcmfmac43430-sdio.bin`, `.clm_blob` | the Wi-Fi chip | The chip has a processor of its own and no program without this file. No open one exists. This one is from linux-firmware: free to pass on, not open source |
| `stock/brcmfmac43430-sdio.bin` | the Wi-Fi chip | Samsung's older one, only a way back until the other has proved itself |
| `BCM43430A1.hcd` | the Bluetooth chip | corrections for the program in the chip's ROM. The ones that are free to pass on are for another crystal |
| `sc8830-avcenc.bin` | the video codec chip | 3248 bytes that the chip loads to encode: a small program and code tables. Nobody has published its instructions. See [video-encoder.md](video-encoder.md) |
| `brcmfmac43430-sdio.txt` | - | no program: the settings of this board (antenna, power limits, crystal), readable text. Measured by the maker; other values can break the radio's limits |
| `sr541.txt` | - | no program: settings for the back camera's sensor, as text. The maker does not say what they mean |

More on the radio in [radio-firmware.md](radio-firmware.md), on the cameras in [camera-sensors.md](camera-sensors.md).

So of everything that runs on the main processor, `gpsd` is the only closed program.

### Why `gpsd` is not replaced

The GPS chip (Broadcom BCM47520) does not give positions. It gives raw measurements over a serial line, in a protocol that is not public, after being loaded and set up by the host. `gpsd` holds all the rest: the start of the chip, the search for satellites, the decoding of their messages, and the calculation of the position. That is a program of 3.1 MB.

A replacement can only be written against a real chip with real satellites: the emulator has neither, and `gpsd` gives up there after its first words to the chip. The open attempt for the related BCM4751 was never finished either. What could be done without the chip is done: everything around `gpsd` is open now, and its messages are described, so that another daemon can take its place later without touching Android's side.
