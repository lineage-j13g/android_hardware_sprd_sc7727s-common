# Notes on the hardware and on what replaced closed files

| File | What it tells |
|---|---|
| [closed-files.md](closed-files.md) | which closed files are gone, which are still needed, and why |
| [video-codec.md](video-codec.md) | the codec chip "VSP": registers and how a slice of H.264 is decoded |
| [video-decoder.md](video-decoder.md) | our H.264 decoder: its parts, its limits, its tests |
| [video-encoder.md](video-encoder.md) | our H.264 encoder: registers, the chip's program, rate control, tests |
| [memory.md](memory.md) | where buffers come from, and the IOMMU for codec and cameras |
| [usb.md](usb.md) | USB to a computer: files, tethering, what Windows needs |
| [gps-daemon.md](gps-daemon.md) | the messages between Android's GPS library and `gpsd` |
| [agps-agent.md](agps-agent.md) | how `gpsd` talks to the modem |
| [camera-sensors.md](camera-sensors.md) | what the two camera sensors are set up with, and the program for the one in the back |
| [radio-firmware.md](radio-firmware.md) | the firmware for Wi-Fi and Bluetooth: where it is from, how to change back, why there is no open one |
| [method.md](method.md) | how these things were found out, and how to do it again |
