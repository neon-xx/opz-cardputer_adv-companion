#!/usr/bin/env python3
"""Make the single Cardputer ADV image: flash it at 0x0 with esptool, or install it with M5Launcher.

M5Launcher re-creates only FAT/SPIFFS/LittleFS data partitions from an image, and gives an *empty* one its default
size (0x70000), which is too small for the pattern-bank store. Padding the merged image up to the "banks" partition
and writing a 16-byte marker there makes Launcher keep the declared size. The firmware overwrites the marker on the
first bank transfer; it never reads it.
"""
import struct
import sys

MARKER = b"OPZ-BANKS-v1\x00\x00\x00\x01"
assert len(MARKER) == 16


def banks_offset(image: bytes) -> tuple[int, int]:
    for i in range(0x8000, 0x8000 + 0xC00, 32):
        entry = image[i:i + 32]
        if entry[:2] != b"\xaa\x50":
            break
        ptype, subtype, offset, size = entry[2], entry[3], *struct.unpack_from("<II", entry, 4)
        label = entry[12:28].split(b"\x00")[0].decode()
        if label == "banks":
            if (ptype, subtype) != (0x01, 0x82):
                sys.exit(f"banks partition must be data/spiffs, found {ptype:#x}/{subtype:#x}")
            return offset, size
    sys.exit("no banks partition in the image's partition table")


def main(merged: str, out: str) -> None:
    image = open(merged, "rb").read()
    offset, size = banks_offset(image)
    if len(image) > offset:
        sys.exit(f"app image ends at {len(image):#x}, past the banks partition at {offset:#x}")
    image += b"\xff" * (offset - len(image)) + MARKER
    open(out, "wb").write(image)
    print(f"{out}: {len(image)} bytes, banks at {offset:#x} ({size:#x} bytes)")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: make_cardputer_bin.py <merged.bin> <out.bin>")
    main(sys.argv[1], sys.argv[2])
