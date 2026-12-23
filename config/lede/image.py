"""Unpack the R3G initramfs uImage and check that it can boot and holds the rescue files."""
from pathlib import Path
import lzma
import re
import struct
import sys
import zlib

LOAD = 0x80001000             # LOADADDR, also where the kernel is unpacked
LOADER = 0x81800000           # LZMA_TEXT_START, where lzma-loader moves itself
WANTED = """
sbin/sysupgrade sbin/swconfig sbin/mtd usr/sbin/ubiformat usr/sbin/dropbear usr/sbin/uhttpd
usr/sbin/nft lib/upgrade/nand.sh lib/upgrade/platform.sh etc/uci-defaults/99-rescue
usr/lib/lua/luci/i18n/base.zh-cn.lmo
""".split()


def unpack(data):
    return lzma.LZMADecompressor(format=lzma.FORMAT_ALONE).decompress(data)


def streams(data, props):
    """Yield (offset, output) of LZMA streams with the given properties byte."""
    for m in re.finditer(re.escape(bytes([props])) + rb"\x00\x00[\x00-\xff]\x00", data, re.S):
        try:
            out = unpack(data[m.start():])
        except lzma.LZMAError:
            continue
        if len(out) > 0x100000:
            yield m.start(), out


def cpio(data):
    """Return {name: (mode, contents)} of a newc archive."""
    files, pos = {}, 0
    while True:
        assert data[pos:pos + 6] == b"070701", "bad cpio header"
        field = [int(data[pos + 6 + i * 8:pos + 14 + i * 8], 16) for i in range(13)]
        name = data[pos + 110:pos + 110 + field[11] - 1].decode()
        body = (pos + 110 + field[11] + 3) & ~3
        if name == "TRAILER!!!":
            return files
        files[name.lstrip("./")] = (field[1], data[body:body + field[6]])
        pos = (body + field[6] + 3) & ~3


image = Path(sys.argv[1]).read_bytes()
magic, crc, _, size, load, entry, payload, *kind = struct.unpack(">7I4B", image[:32])
assert magic == 0x27051956 and kind == [5, 5, 2, 0], "not a MIPS Linux kernel uImage"
assert size == len(image) - 64 and load == entry == LOAD
assert zlib.crc32(image[:4] + bytes(4) + image[8:64]) == crc, "uImage header CRC"
assert zlib.crc32(image[64:]) == payload, "uImage data CRC"
assert size < LOADER - LOAD, "lzma-loader would overwrite itself while moving"

_, kernel = next(streams(image, 0x6D))
print(f"image {len(image)} bytes, kernel with initramfs {len(kernel)} bytes, "
      f"{LOADER - LOAD - len(kernel)} bytes below lzma-loader")
assert len(kernel) < LOADER - LOAD, "unpacked kernel would overwrite lzma-loader"
assert b"xiaomi,mi-router-3g\0" in kernel, "R3G device tree is missing"

archive = next(out for _, out in streams(kernel, 0x6D) if out[:6] == b"070701")
files = cpio(archive)
print("initramfs", len(archive), "bytes,", len(files), "entries")
missing = [f for f in WANTED if f not in files]
assert not missing, f"missing from initramfs: {missing}"
mode, shadow = files["etc/shadow"]
assert mode & 0o777 == 0o600, "etc/shadow is not mode 600"
if len(sys.argv) > 2:
    root = next(l.split(b":")[1] for l in shadow.splitlines() if l.startswith(b"root:"))
    assert root == Path(sys.argv[2]).read_bytes().strip(), "root credential differs"
