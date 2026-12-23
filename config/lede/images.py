"""Check the R3G kernel1, rootfs0 and sysupgrade images in the given directory."""
from pathlib import Path
import struct
import sys
import tarfile
import zlib

BOARD = "xiaomi_mi-router-3g"
PEB = 0x20000                 # NAND erase block
KERNEL_PART = 0x400000        # DTS partition "kernel"
UBI_PART = 0x7580000          # DTS partition "ubi"


def image(suffix):
    path, = Path(sys.argv[1]).glob(f"*{BOARD}-squashfs-{suffix}.bin")
    print(path.name, path.stat().st_size, "bytes")
    return path


def check_uimage(data):
    magic, crc, _, size, load, entry, payload, *kind = struct.unpack(">7I4B", data[:32])
    assert magic == 0x27051956 and kind == [5, 5, 2, 0], "not a MIPS Linux kernel uImage"
    assert size == len(data) - 64 and load == entry == 0x80001000
    assert zlib.crc32(data[:4] + bytes(4) + data[8:64]) == crc, "uImage header CRC"
    assert zlib.crc32(data[64:]) == payload, "uImage data CRC"


def ubi_volumes(data):
    """Return {volume name: contents} after checking every erase block header."""
    assert len(data) % PEB == 0, "UBI image is not a whole number of 128 KiB blocks"
    lebs = {}
    for offset in range(0, len(data), PEB):
        peb = data[offset:offset + PEB]
        if peb.count(0xFF) == PEB:
            continue
        assert peb[:4] == b"UBI#", f"bad UBI header at {offset:#x}"
        vid, start = struct.unpack(">II", peb[16:24])
        assert (vid, start) == (2048, 4096), "UBI layout is not for 2048 byte pages"
        if peb[vid:vid + 4] == b"UBI!":
            volume, leb = struct.unpack(">II", peb[vid + 8:vid + 16])
            lebs.setdefault(volume, {})[leb] = peb[start:]
    table = lebs.pop(0x7FFFEFFF)[0]
    volumes = {}
    for index in range(128):
        record = table[index * 172:(index + 1) * 172]
        if struct.unpack(">I", record[:4])[0]:
            length = struct.unpack(">H", record[14:16])[0]
            blocks = lebs.get(index, {})
            assert sorted(blocks) == list(range(len(blocks))), "missing UBI blocks"
            volumes[record[16:16 + length].decode()] = b"".join(blocks[i] for i in sorted(blocks))
    return volumes


kernel = image("kernel1").read_bytes()
assert len(kernel) <= KERNEL_PART, "kernel exceeds its 4 MiB partition"
check_uimage(kernel)

ubi = image("rootfs0").read_bytes()
assert len(ubi) <= UBI_PART, "rootfs exceeds the UBI partition"
volumes = ubi_volumes(ubi)
print("UBI volumes:", list(volumes))
assert list(volumes) == ["rootfs", "rootfs_data"]

path = image("sysupgrade")
with tarfile.open(path) as tar:
    prefix = f"sysupgrade-{BOARD}/"
    names = {n for n in tar.getnames() if n.startswith(prefix)}
    assert names == {prefix + n for n in ("CONTROL", "kernel", "root")}, names
    assert tar.extractfile(prefix + "CONTROL").read() == f"BOARD={BOARD}\n".encode()
    assert tar.extractfile(prefix + "kernel").read() == kernel, "sysupgrade kernel differs"
    root = tar.extractfile(prefix + "root").read()
assert root[:4] == b"hsqs", "sysupgrade root is not squashfs"
used = struct.unpack("<Q", root[40:48])[0]
assert used <= len(root) and volumes["rootfs"][:used] == root[:used], "UBI rootfs differs"
assert b'"xiaomi,mi-router-3g"' in path.read_bytes()[-4096:], "device metadata is missing"
print("squashfs", used, "bytes; UBI and sysupgrade carry the same kernel and rootfs")
