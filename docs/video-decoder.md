# The H.264 decoder

| File in `omx/` | |
|---|---|
| `avc/Bits` | reads the bits of a unit |
| `avc/Headers` | parameter sets and slice headers |
| `avc/Decoder` | reference pictures and their lists, marking, order for the screen, lost data |
| `avc/Vsp`, `avc/Cabac` | one slice on the chip, see [video-codec.md](video-codec.md) |
| `VspDevice` | the chip through `/dev/sprd_vsp` |
| `DmaBuffer` | contiguous memory from ION |
| `AvcDecoder`, `Plugin` | Android's side: the OMX component `OMX.sprd.h264.decoder` |

`avc/` does not depend on Android and can be built on a PC.

## What it can do

Baseline, Main and High profile, up to 1280x720 in Android (the chip's registers allow more, but memory for it is short). Not: interlaced video, more than 8 bits, other color formats than 4:2:0, groups of slices (FMO), slices in parts. The chip has no way to do these, or none is known. The decoder reports an error for them.

## Where the pictures go

An app gets them as planes in memory, or in the buffers of a window. Every player has a window. For it, the component has three of Android's additions to OpenMAX (`enableAndroidNativeBuffers`, `getAndroidNativeBufferUsage`, `storeANWBufferInMetadata`): each output header then names a buffer of the window, and the picture is copied there as NV12, the layout that the cameras use too. The display can show it without the GPU.

Until 2026-12-29 this was missing, and Android did not start the decoder for players: there was sound without a picture.

## What it does differently from the closed one

* A picture of which parts are lost or damaged gets these parts from the picture before. The old one waited for the next key picture.
* A picture that was lost leaves a stand-in that shares the memory of the one before. The old one did the same, but could give that memory away while it was still in use.
* The order for the screen follows the standard. If a stream does not say how many pictures can overtake each other, the decoder waits for as many as the level allows. In Baseline it waits only once it has seen such a case, so that live video has no delay.

## Tests

| Test | Result |
|---|---|
| all registers and references of each slice against the closed library, 74 streams (conformance streams, openh264's test set, own ones from x264) | 28459 of 28468 slices the same. The 9 others are in two streams with lost pictures: once the old library's mistake from above; in the other the old one leaves out a picture that ours shows, so that the counting is off by one |
| order of the pictures against ffmpeg | the same in all streams that the chip can do |
| damaged streams and a failing chip, with the address and undefined behavior sanitizers | over 10000 without an error |
| `damage.py`: lost part of a picture | filled from the one before |
| Android 9 in the emulator, against the software decoder | a clip of 22 pictures the same, in memory and in a window; also after a jump and with a change of size |
| the phone, 2026-12-29 | 320x240 and 354x202: all right. 352x288, 640x368 and 1280x720: **wrong pictures, not the same ones each time**. Cause unknown; `sc8830_haltest chip FILE` decodes in several ways to find it |

The registers were compared, not the pictures, as the chip exists only in the phone. That the same registers give the right pictures there is known from the closed library: with our kernel driver it decoded a clip of 90 pictures without a difference.

Until that is solved, Android uses its software decoder. `setprop persist.vendor.media.h264_chip true` turns the chip on.
