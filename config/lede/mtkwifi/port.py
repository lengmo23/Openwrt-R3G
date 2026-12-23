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
    with (src / ap / "Makefile").open("a", newline="") as f:
        # Linux 6.15 ignores EXTRA_CFLAGS.
        f.write("\nccflags-y += $(EXTRA_CFLAGS) -fno-diagnostics-show-caret\n"
                f"ccflags-y += -I$(src)/../{core}/compat -include $(src)/../{core}/compat/compat-6.18.h\n")
