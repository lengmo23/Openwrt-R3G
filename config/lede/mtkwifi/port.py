"""Adapt LEDE's MT7603E and MT7612E vendor drivers to Linux 6.18.

Usage: port.py <package/lean/mt/drivers>. The driver sources stay in the LEDE tree and are
edited in place there. This repository holds none of them.
"""
from pathlib import Path
import re
import shutil
import sys

root = Path(sys.argv[1])
here = Path(__file__).resolve().parent
DRIVERS = {"mt7603e": ("mt7603_wifi", "mt7603_wifi_ap"), "mt7612e": ("mt76x2", "mt76x2_ap")}


def edit(path, *rules):
    """Apply (regex, replacement, expected count) rules. A changed source stops the build."""
    text = path.read_text(encoding="utf-8", errors="surrogateescape")
    for pattern, repl, count in rules:
        text, n = re.subn(pattern, repl, text, flags=re.M)
        assert n == count, f"{path}: {pattern!r} matched {n} times, expected {count}"
    path.write_text(text, encoding="utf-8", errors="surrogateescape", newline="")


for name, (core, ap) in DRIVERS.items():
    src = root / name / "src"
    shutil.copytree(here / "compat", src / core / "compat", dirs_exist_ok=True)
    # set_fs() is gone. Its callers are already compiled out, only the declarations remain.
    edit(src / core / "include/os/rt_linux.h", (r"^\s*mm_segment_t\s+fs;\n", "", 1))
    # dev_addr is read-only since 5.17 and has to go through dev_addr_set().
    edit(src / core / "os/linux/rt_linux.c",
         (r"^\s*mm_segment_t\s+orig_fs;\n", "", 3),
         (r"NdisMoveMemory\(net_dev->dev_addr, pMacAddr, 6\);", "dev_addr_set(net_dev, pMacAddr);", 1),
         (r"NdisMoveMemory\(pNetDev->dev_addr, &pDevOpHook->devAddr\[0\],\s*MAC_ADDR_LEN\);",
          "dev_addr_set(pNetDev, &pDevOpHook->devAddr[0]);", 1))
    edit(src / core / "ap/ap.c",
         (r"NdisMoveMemory\(RTMP_OS_NETDEV_GET_PHYADDR\(wdev->if_dev\),\s*wdev->if_addr, MAC_ADDR_LEN\);",
          "dev_addr_set(wdev->if_dev, wdev->if_addr);", 1))
    with (src / ap / "Makefile").open("a", newline="") as f:
        # Linux 6.15 ignores EXTRA_CFLAGS.
        # The drivers copy across struct members on purpose, which FORTIFY_SOURCE turns into a panic.
        # They also index past trailing [1] arrays. The kernel's -fstrict-flex-arrays=3 makes that
        # undefined, so GCC may cut such loops short. GCC 12 in the driver job lacks the option.
        f.write("\nccflags-y += $(EXTRA_CFLAGS) -D__NO_FORTIFY\n"
                "ccflags-y += $(call cc-option,-fstrict-flex-arrays=0)\n"
                "ccflags-y += -fno-diagnostics-show-caret\n"
                f"ccflags-y += -I$(src)/../{core}/compat -include $(src)/../{core}/compat/compat-6.18.h\n")
