"""Compare the preflight kernel config with the config left by the image build.

include/kernel-defaults.mk (Kernel/Configure/Initramfs) rewrites INITRAMFS_* and
RD_* in place before linking the RAM image, and RD_* selects DECOMPRESS_*. No
other symbol may change. A missing symbol means the same as "is not set".
"""
import re
import sys

REQUIRED = """
SWCONFIG=y NET_MT7621_VENDOR=y NET_MEDIATEK_DBG=y NET_MEDIATEK_HNAT=m MT753X_GSW=m
NET_MEDIATEK_SOC=n NET_DSA=n MTD_NAND_MT7621=y MTD_UBI=y MTD_UBI_BLOCK=y
UBIFS_FS=y SQUASHFS=y SQUASHFS_XZ=y BLK_DEV_INITRD=y PCIE_MT7621=y
""".split()
REWRITTEN = ("INITRAMFS_", "RD_", "DECOMPRESS_")


def load(path):
    symbols = {}
    for line in open(path):
        m = re.match(r"(?:# )?CONFIG_(\w+)(?:=(.*)| is not set)$", line.rstrip("\n"))
        if m:
            symbols[m[1]] = m[2] or "n"
    return symbols


before, after = load(sys.argv[1]), load(sys.argv[2])
assert len(before) > 1000 and len(after) > 1000, "not a full kernel config"
bad = False
for name in sorted(before.keys() | after.keys()):
    old, new = before.get(name, "n"), after.get(name, "n")
    if old != new:
        expected = name.startswith(REWRITTEN)
        bad |= not expected
        print("expected" if expected else "UNEXPECTED", name, old, "->", new)
for item in REQUIRED:
    name, value = item.split("=")
    if after.get(name, "n") != value:
        bad = True
        print("WRONG", name, "is", after.get(name, "n"), "instead of", value)
sys.exit(bad)
