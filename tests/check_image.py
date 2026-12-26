"""Sanity check the raw application image before uploading / after download."""
import struct
import sys
from pathlib import Path

image = Path(sys.argv[1]).read_bytes()
sp, reset = struct.unpack_from("<II", image)
assert 0 < len(image) <= 256 * 1024
assert sp == 0x20000000 + 102 * 1024 and not sp % 8
assert reset & 1 and 0x08000000 <= reset - 1 < 0x08000000 + len(image)
print(f"{len(image)} bytes, SP={sp:#010x}, Reset={reset:#010x}")
