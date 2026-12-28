# The two camera sensors

A sensor starts empty: the kernel's `sr541` driver sends it a long list of register values first. The lists are files in `/vendor/firmware`, and the Android build makes them out of text (`camera/sensors/mkfw.py`, which also describes the format).

| File on the phone | Made from | Open? |
|---|---|---|
| `sr200pc20.fw`, front | `camera/sensors/sr200pc20.txt` | yes, GPL-2.0-or-later |
| `sr541.fw`, back | the program `camera/sensors/sr541_patch.c` | yes, Apache-2.0 |
| | the settings `sr541.txt` in the phone's vendor tree | no |

## Front: SR200PC20

Samsung published a list with comments for this sensor in the GPL kernel of the Galaxy S III. `sr200pc20.txt` is that list. 815 of its 1035 lines are as published, 204 have another value here and 16 are new; each of those is marked with `[was ...]` or `[new]`. Their values are the ones that this platform used before. The finished file is the same as before, byte for byte.

## Back: SR541

Nobody has published a list for this sensor. But it is not only settings: 2036 bytes of the old list were a **program**. The sensor has an ARM processor of its own (ARMv6-M) that does exposure, white balance and focus with a program in ROM. That program calls some functions through pointers in memory, and the list replaced twelve of them.

`sr541_patch.c` is new code for these twelve:

| Pointer | Function here | What it does |
|---|---|---|
| `2000055c` | `weigh` | mean brightness of the picture's parts, each with its weight; starts the search for flicker again after a change |
| `20000578` | `brightness` | corrects the brightness that the exposure aims at |
| `2000058c` | `flicker_step` | counts pictures while it looks for 50 or 60 Hz flicker |
| `20001c7c` | `read_gains` | takes over the gains |
| `20001ce0` | `set_gains` | writes the gains |
| `20001c9c` | `share_gains` | divides the gain between the sensor's stages |
| `20002c9c` | `focus_begin` | before focusing |
| `20002ca0` | `focus_reset` | puts the focus back |
| `20002cac` | `window_begins` | where the window for focusing begins |
| `20002cc8` | `search_step` | one step of the search for the sharpest position |
| `20002d00` | `each_frame` | with each picture |
| `20002d0c` | `focus_step` | decides what the focus does next |

The names are guesses from what the code does. Addresses in the ROM (division, float arithmetic, a few actions) are at the top of the source.

What is left in `sr541.txt` are numbers whose meaning the maker does not tell. Settings for seven picture sizes that nothing here uses are gone from it, and the program is, so 2195 of 3919 values are left.

### How the program was checked

`tests/camera/patch.py` runs the old and the new program in a processor emulator (Unicorn), both with the same random memory. After each function the memory has to be the same, and so do all calls into the ROM with their values, all accesses to the chip's registers in their order, and the registers that a function must keep.

* 6000 random cases for each of the twelve functions: no difference.
* Every conditional branch of both programs was seen going both ways.
* To test the test, single bits of the new program were turned over: 188 and 184 of 200 were noticed with 150 cases for each function. Of those that were missed, the ones looked at were rare cases, noticed with more rounds, or changed nothing (filling between functions, bits that the processor ignores).
* The new program is smaller (1968 bytes) and needs no more stack than the old one at its deepest (40 bytes).

What a PC cannot show: the ROM is not known, only what is called in it, and the sensor's timing. **The new program has not run in a real sensor yet.** If the back camera's picture is too dark, too bright or never sharp, this is the first place to look.

### Changing the program

```
camera/sensors/program.sh          # needs arm-linux-gnueabi-gcc 13.3 for the same bytes
tests/camera/patch.py OLD.fw camera/sensors/sr541_patch.hex 6000
```

`OLD.fw` is `proprietary/firmware/sr541.fw` of commit `bb0ed4d` in the phone's vendor tree. The build uses `sr541_patch.hex`, so that the phone gets the bytes that were checked and the build needs no second compiler.
