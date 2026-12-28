# How it was found out

1. The closed library was decompiled with Ghidra to see its structure, its registers and its messages.
2. It was then **run** on a PC, in a processor emulator (Unicorn), with everything around it replaced by a model: a codec chip that reads bits and writes down all registers, or a `gpsd` that only listens.
3. From both came a description, the other files in this folder.
4. The new code was written from the description and from the public standard (ITU-T H.264, Android's `gps.h`).
5. New and old then got the same input in the same bench, and what they told the chip or `gpsd` was compared, piece by piece.

The benches are in `tests/avc`, `tests/gps` and `tests/camera` (see [camera-sensors.md](camera-sensors.md)). They hold no closed code. To compare again, take the closed libraries out of the firmware of your own phone, put them into a folder, and:

```
export CLOSED=/that/folder
pip install unicorn pyelftools

tests/avc/compare.py some.264           # what both tell the codec
tests/gps/agent.py                      # the modem agent
mmma hardware/sprd/sc7727s-common/gps/hal
HAL=$OUT/system/vendor/lib/gps.sc8830.test.so tests/gps/compare.py
```

Without closed files:

```
tests/avc/order.py some.264             # order of the pictures against ffmpeg
tests/avc/damage.py                     # lost parts of a picture
tests/avc/fuzz.sh 1 60 some.264         # damaged streams, address sanitizer
```

On the phone or in the emulator, `sc8830_haltest video FILE.264` decodes with the chip and in software and compares every picture. `tests/avc/clip.py` makes a clip that the emulator's simple codec can decode.
