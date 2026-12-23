#!/usr/bin/env python3
"""Reproduce MTK HNAT patch compatibility checks on the pinned R3G kernel files.
This is a preflight, not a kernel build and not a flashable firmware.
"""
import concurrent.futures
import pathlib
import re
import subprocess
import tempfile
import tarfile

OWRT = "9b2171e9c4934faed2e074f9075c26686b55b505"
SDK = "73cec6695fab17032a668a0b12fe536d83dfcaa2"
KERNEL = "v6.12.122"
SDK_ROOT = "autobuild/unified/global/logan_common/25.12/files/target/linux/mediatek"
SDK_URL = f"https://raw.githubusercontent.com/mediatek/mtk-openwrt-feeds/{SDK}/{SDK_ROOT}"
PATCH_DIRS = (
    "target/linux/generic/backport-6.12",
    "target/linux/generic/pending-6.12",
    "target/linux/generic/hack-6.12",
    "target/linux/ramips/patches-6.12",
)
ETH = "drivers/net/ethernet/mediatek/"
NETDEV = "include/linux/netdevice.h"


def run(args, **kw):
    return subprocess.run(args, check=True, **kw)


def download(url, dest):
    dest.parent.mkdir(parents=True, exist_ok=True)
    run(["curl", "--fail", "--location", "--silent", "--show-error", "--retry", "2",
         "--max-time", "90", url, "-o", str(dest)])


def main():
    with tempfile.TemporaryDirectory(prefix="r3g-mtk-audit-") as work:
        root = pathlib.Path(work)
        source = root / "openwrt"
        source.mkdir()
        archive = root / "openwrt.tar.gz"
        download(f"https://codeload.github.com/openwrt/openwrt/tar.gz/{OWRT}", archive)
        # Extract only regular patch files under the four known target directories.
        with tarfile.open(archive, "r:gz") as tar:
            for member in tar:
                parts = pathlib.PurePosixPath(member.name).parts
                relative = pathlib.PurePosixPath(*parts[1:])
                if (member.isfile() and str(relative.parent) in PATCH_DIRS
                        and relative.suffix == ".patch"):
                    dest = source / str(relative)
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    dest.write_bytes(tar.extractfile(member).read())
        target = root / "linux"
        target.mkdir()
        files = {NETDEV, ETH + "Kconfig", ETH + "Makefile", ETH + "mtk_eth_soc.c"}
        patches = []
        for dirname in PATCH_DIRS:
            for patch in sorted((source / dirname).glob("*.patch")):
                chunks = []
                for diff in re.split(r"(?m)(?=^--- (?:a/|/dev/null))",
                                     patch.read_text(errors="replace"))[1:]:
                    m = re.match(r"^--- (?:a/([^\n\t]+)|/dev/null).*\n\+\+\+ (?:b/([^\n\t]+)|/dev/null)", diff)
                    if not m:
                        continue
                    old, new = m.groups()
                    name = new or old
                    if name.startswith(ETH) or name == NETDEV:
                        if old:
                            files.add(old)
                        chunks.append(diff)
                if chunks:
                    patches.append((patch.name, "".join(chunks)))

        def fetch(name):
            download(f"https://raw.githubusercontent.com/gregkh/linux/{KERNEL}/{name}",
                     target / name)

        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
            list(pool.map(fetch, sorted(files)))
        print(f"OpenWrt {OWRT}; Linux {KERNEL}; MTK {SDK}", flush=True)
        for name, content in patches:
            run(["patch", "--batch", "--forward", "-p1", "--fuzz=0"],
                cwd=target, input=content, text=True, stdout=subprocess.DEVNULL)
            print(f"OpenWrt patch applied: {name}", flush=True)
        sdk_patch = root / "sdk-eth.patch"
        download(f"{SDK_URL}/patches-6.12/999-eth-91-mtk_eth_soc-add-mtkhnat-driver-support.patch",
                 sdk_patch)
        sdk_hook = root / "hnat_nf_hook.c"
        download(f"{SDK_URL}/files-6.12/{ETH}mtk_hnat/hnat_nf_hook.c", sdk_hook)
        result = subprocess.run(["patch", "--batch", "--dry-run", "-p1", "--fuzz=0",
                                 "-i", str(sdk_patch)], cwd=target)
        netdev = (target / NETDEV).read_text()
        hook = sdk_hook.read_text()
        missing = [api for api in ("ndo_flow_offload_check", "ndo_flow_offload_stats64_add")
                   if api in hook and api not in netdev]
        for api in missing:
            print("Missing SDK netdevice API:", api, flush=True)
        if '../mtk_eth_reset.h' in hook:
            print("SDK HNAT requires the vendor Ethernet reset header; not in this target replay.", flush=True)
        if result.returncode or missing:
            print("BLOCKED: direct SDK Ethernet/HNAT integration is not compatible. "
                  "No kernel module or firmware has been built.", flush=True)
            return 2
        print("Patch preflight passed; actual module compilation and hardware validation still required.")
        return 0


if __name__ == "__main__":
    raise SystemExit(main())
