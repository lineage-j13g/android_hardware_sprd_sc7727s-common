# Closed files: gone and left

## Gone

| Closed file | By | What does it now |
|---|---|---|
| `libomx_avcdec_hw_sprd.so` | Spreadtrum | `omx/avc/`, H.264 on the codec chip |
| `gps.default.so` | Broadcom, Samsung | `gps/hal/`, module `gps.sc8830` |
| `libsprd_agps_agent.so` | Spreadtrum | `gps/agps/`, same name, because `gpsd` asks for it |

Our versions are new code. Nothing of the old files is in them, neither parts of the program nor translated listings; what was taken over are facts: numbers of registers and messages, their order, and tables from public standards.

## Left

They are in the phone's vendor tree (`android_vendor_samsung_j13g`).

| File | Runs on | Why it stays |
|---|---|---|
| `gpsd` | main processor | see below |
| `brcmfmac43430-sdio.bin` | the Wi-Fi chip | The chip has a processor of its own and no program without this file. Nobody has published an open one for this chip. The driver on our side, `brcmfmac`, is open |
| `BCM43430A1.hcd` | the Bluetooth chip | the same: corrections for the program in the chip's ROM |
| `brcmfmac43430-sdio.txt` | - | no program: the settings of this board (antenna, power limits, crystal), readable text. Measured by the maker; other values can break the radio's limits |
| `sr541.fw`, `sr200pc20.fw` | - | no program: register settings for the two camera sensors, in a format of our own. The makers of the sensors do not publish what most of these registers do |

So of everything that runs on the main processor, `gpsd` is the only closed program.

### Why `gpsd` is not replaced

The GPS chip (Broadcom BCM47520) does not give positions. It gives raw measurements over a serial line, in a protocol that is not public, after being loaded and set up by the host. `gpsd` holds all the rest: the start of the chip, the search for satellites, the decoding of their messages, and the calculation of the position. That is a program of 3.1 MB.

A replacement can only be written against a real chip with real satellites: the emulator has neither, and `gpsd` gives up there after its first words to the chip. The open attempt for the related BCM4751 was never finished either. What could be done without the chip is done: everything around `gpsd` is open now, and its messages are described, so that another daemon can take its place later without touching Android's side.
