# Memory for pictures

| Who | Needs | Gets it from |
|---|---|---|
| screen (DISPC) | one piece, it has no address translation | ION's contiguous heap, 48 MB set aside at start and lent to others meanwhile |
| GPU | anything | its own memory; windows from gralloc |
| video codec, cameras | one piece for their own eyes | anything, through the IOMMU |

`gralloc` asks for contiguous memory where a picture may go straight to the screen, and takes scattered memory when there is none left. The codec's own buffers are scattered since the kernel has a driver for the IOMMU (`drivers/iommu/sprd-scx30g-iommu.c`); without it, `DmaBuffer` goes back to contiguous memory by itself. A 720p decoder needs some 10 MB that the screen now does not miss.

## The IOMMU

One for codec, JPEG and cameras together, at 0x60f00000. The kernel of the phone's maker had it at work too.

| Address | |
|---|---|
| 0x60f00000 | 32768 words, one for each 4 KiB of a window of 128 MB: address of the page, or 0xffffffff |
| 0x60f20000 | bit 0 on, bit 1 TLB on, bit 2 clock for the table; bits 20-31 where the window starts (0x20000000) |

* After a change of the table the TLB goes off and on: it also remembers empty entries.
* The table is lost with the power of the multimedia block. The driver keeps a copy, and codec and cameras hold the IOMMU awake while they work (device links).
* There is no report of wrong addresses. What happens to addresses outside of the window is not known; no driver uses any.

Codec and cameras see addresses from 0x20000000 on. `sc8830_haltest chip` prints them.

## Tests

| Emulator, 2026-12-29 | |
|---|---|
| decoder, all ways of `haltest chip` and `haltest video` | right, from scattered memory |
| both cameras: preview, photos, video | right |
| encoder, from the cameras' kind of window without a copy | right |
| the phone | **not tried yet** |

The emulator's IOMMU counts errors: entries used although they had changed, addresses without a page, use without power or clock, and addresses outside of the window. All were 0.
