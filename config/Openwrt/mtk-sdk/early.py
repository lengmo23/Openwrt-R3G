"""Run from configured OpenWrt tree. Stage only verified, patched SDK inputs."""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
from tempfile import TemporaryDirectory
import re
import shutil
import subprocess
import sys
from preflight import SDK_URL, KERNEL, ETH, PATCH_DIRS, download

here = Path(__file__).resolve().parent
cache = Path(sys.argv[1]).resolve()
cache.mkdir(exist_ok=True)
sdk = cache / "vendor"
sdk.mkdir(exist_ok=True)
files = {ETH+"mtk_ppe.c", ETH+"mtk_ppe.h", ETH+"mtk_eth_soc.c", ETH+"mtk_eth_soc.h",
         "net/netfilter/core.c", "net/netfilter/nf_tables_api.c", ETH+"mtk_ppe_offload.c", "net/Kconfig",
         "include/linux/skbuff.h", "net/core/skbuff.c", "include/linux/netdevice.h",
         "drivers/net/ppp/ppp_generic.c", "drivers/clk/ralink/clk-mt7621.c"}
digests = here / "sdk.sha256"
names = [line.split()[1] for line in digests.read_text().splitlines()]

def require(ok, msg):
    if not ok:
        raise SystemExit(msg)

def fetch(name):
    if name in names:
        url = f"{SDK_URL}/files-6.12/{ETH}mtk_hnat/{name}"
        dest = cache/name
    else:
        url = f"https://raw.githubusercontent.com/gregkh/linux/{KERNEL}/{name}"
        dest = cache / Path(name).name
    if not dest.exists():
        download(url, dest)

def apply(tree, data):
    subprocess.run(["patch", "-s", "--batch", "--forward", "--fuzz=0", "-p1"],
                   input=data, cwd=tree, check=True)

resolved = Path(sys.argv[2]).read_text().splitlines()
for pkg in ["nf-conntrack", "nf-flow", "nft-offload"]:
    require(f"CONFIG_PACKAGE_kmod-{pkg}=y" in resolved, "Missing kmod-"+pkg)
ramips = Path("target/linux/ramips")
config = (ramips/"mt7621/config-6.12").read_text().splitlines()
for flag in ["SOC_MT7621", "NET_MEDIATEK_SOC", "NET_DSA", "NET_DSA_MT7530", "NET_DSA_TAG_MTK"]:
    require(f"CONFIG_{flag}=y" in config, "Missing MT7621 prerequisite: "+flag)
require("CONFIG_SWCONFIG=y" not in config, "unexpected switch architecture")
dts_path = "target/linux/ramips/dts/mt7621_xiaomi_mi-router-3g.dts"
with TemporaryDirectory() as tmp:
    dest = Path(tmp)/dts_path
    dest.parent.mkdir(parents=True)
    shutil.copyfile(dts_path, dest)
    apply(tmp, (here/"dts-owner.patch").read_bytes())
    dts = dest.read_text()
require(dts.count('compatible = "mediatek,mtk-hnat_v1";') == 1 and "mtketh-soc = <&ethernet>;" in dts,
        "vendor PPE node missing")
for port, label in enumerate(["wan", "lan2", "lan1"], 1):
    require(re.search(r'port@%d\s*\{[^}]*label\s*=\s*"%s"' % (port, label),dts),
            "R3G port mapping changed: "+label)

with ThreadPoolExecutor(max_workers=5) as pool:
    list(pool.map(fetch, sorted(files)+names))
for hashes in [digests, here/"kernel-inputs.sha256"]:
    subprocess.run(["sha256sum","-c",str(hashes)],cwd=cache,check=True)
for name in names:
    shutil.copyfile(cache/name, sdk/name)
for name in ["mt7621-v1.patch","wired-path.patch","v1-drain.patch","v1-guard.patch","v1-takeover.patch","v1-claim.patch"]:
    apply(sdk, (here/name).read_bytes())
for src in sdk.glob("*.[ch]"):
    require(not re.search(r'\b(?:ndo_flow_offload_check|ndo_flow_offload_stats64_add|flow_offload_hw_path|dsa_queue_count)\b',src.read_text()),
            "legacy API in "+src.name)
core = (sdk/"hnat.c").read_text()
guard = """if (!hnat_priv->eth->r3g_vendor_ppe ||
        hnat_priv->eth->soc->offload_version || hnat_priv->eth->ppe[0]) {
        put_device(&eth_pdev->dev);
        return -EBUSY;
    }"""
before_map, marker, _ = core.partition("hnat_priv->fe_base = devm_ioremap")
require(marker and " ".join(guard.split()) in " ".join(before_map.split()) and
        "hnat_priv->ppe_num = 1;" in core, "PPE ownership changed")
require(before_map.index("!hnat_priv->eth->r3g_vendor_ppe") < before_map.index("R3G_PPE_UNUSED, R3G_PPE_VENDOR"),
        "the vendor driver must claim the PPE before it maps registers")
body = core[core.index("int hnat_enable_hook(void)"):core.index("int hnat_warm_init(void)")]
require("r3g_bind_start()" in body and "hnat_register_nf_hooks" not in core and
        "hnat_init_debugfs" not in core and "hnat_api_init" not in core,
        "a vendor path can write entries behind the binding table")
for src in ["r3g_watch.c","r3g_lifecycle.c"]:
    require(not re.search(r'\b(?:writel|mtk_foe_entry_commit|mtk_foe_entry_clear|mtk_ppe_start|mtk_ppe_stop|mtk_flow_offload_cmd)\s*\(', (here/src).read_text()),
            "PPE writer in observer "+src)
with TemporaryDirectory() as tmp:
    root = Path(tmp)
    for name in files:
        dest = root/name
        dest.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(cache/dest.name,dest)
    for dirname in PATCH_DIRS:
        for patch in sorted(Path(dirname).glob("*.patch")):
            for chunk in re.split(rb'(?m)(?=^--- (?:a/|/dev/null))',patch.read_bytes()):
                m = re.match(rb'^--- a/([^\t\n ]+)',chunk)
                if m and m[1].decode() in files:
                    apply(root, chunk)
    for patch in sorted(here.glob("999-*.patch")):
        apply(root,patch.read_bytes())
    apply(root,(here/"cpu-overclock.patch").read_bytes())  # overclocked images only
    # Run the module's own r3g_v1.h against the patched headers and native encoder.
    subprocess.run([sys.executable,str(here/"v1_gen.py"),str(sdk/"hnat.h"),str(root/ETH),tmp],check=True)
    test = root/"v1-test"
    subprocess.run(["clang","-I",tmp,"-I",str(here),"-O1","-Wall","-Wextra","-Werror",
                    "-Wno-unused-parameter","-fsanitize=undefined","-fno-sanitize-recover=all",
                    str(here/"v1_test.c"),"-o",str(test)],check=True)
    subprocess.run([str(test)],check=True)
    ppe = (root/ETH/"mtk_ppe.c").read_text()
    require(ppe.index("__mtk_foe_entry_commit(ppe, &entry->data, hash)") <
            ppe.index("r3g_map(ppe, entry, skb, hash)") and
            ppe.index("mtk_ppe_cache_clear(ppe);", ppe.index("__mtk_foe_entry_clear(")) <
            ppe.index("r3g_unmap(entry, set_state"), "wrong native map/clear order")
    net = (root/"include/linux/netdevice.h").read_text()
    for api in ["dev_fill_forward_path(", "DEV_PATH_DSA", "DEV_PATH_BRIDGE"]:
        require(api in net,"forwarding API changed: "+api)
    soc = (root/ETH/"mtk_eth_soc.c").read_text()
    probe = soc[soc.index("static int mtk_probe("):]
    require(probe.index("if (mtk_vendor_ppe(eth))") < probe.index("soc->offload_version = 0;") <
            probe.index("eth->r3g_vendor_ppe = true;") < probe.index("devm_platform_ioremap_resource("),
            "PPE must be ceded before any register is mapped")
    give = soc[soc.index("static ssize_t r3g_ppe_store("):soc.index("static DEVICE_ATTR_RW(r3g_ppe);")]
    steps = ["rtnl_trylock()", "netif_running(", "R3G_PPE_UNUSED, R3G_PPE_NATIVE", "soc->offload_version = 1;",
             "mtk_ppe_init(", "mtk_eth_offload_init(", "eth->r3g_vendor_ppe = false;"]
    pos = [give.index(x) for x in steps]
    require(pos == sorted(pos), "the native driver may take the PPE only while idle and unclaimed")
    rx = soc[soc.index("static int mtk_poll_rx("):]
    require(rx.index("skb_put(skb, pktlen);") < rx.index("rcu_dereference_bh(r3g_bound_rx)") <
            rx.index("eth_type_trans(skb, netdev)"), "translated frames must not reach the stack")
    ppp = (root/"drivers/net/ppp/ppp_generic.c").read_text()
    require("*rx = saved;\n\t\t\t}\n\t\t\tnetif_rx(skb);" in ppp, "PPPoE input loses the PPE slot")
    nft = (root/"net/netfilter/nf_tables_api.c").read_text()
    nft = nft[nft.index("static int nf_tables_commit(struct net *net"):]
    require(nft.index("net->nft.gencursor = nft_gencursor_next(net);") <
            nft.index("blocking_notifier_call_chain(&r3g_ruleset_chain, 0, net);") <
            nft.index("nf_tables_commit_release(net);"), "revocation must follow the generation switch")
    fe = soc.split("static void mtk_pending_work(struct work_struct *work)\n{")[-1]
    events = ["atomic_or(1, &r3g_rx_epoch)", "&r3g_fe_reset_chain, 0", "mtk_stop(",
              "if (!mtk_hw_init(eth, true))", "&r3g_fe_reset_chain, 1", "atomic_inc(&r3g_rx_epoch)", "mtk_open(",
              "&r3g_fe_reset_chain, 2"]
    pos = [fe.index(x) for x in events]
    require(pos == sorted(pos), "reset lifecycle changed")
    off = (root/ETH/"mtk_ppe_offload.c").read_text()
    require(off.index("rhashtable_insert_fast(") < off.index("R3G_ADD, &ev") and
            off.index("R3G_REVOKE, &ev") < off.index("mtk_foe_entry_clear(",off.index("mtk_flow_offload_destroy(")),
            "unexpected add or revoke order")
subprocess.run([sys.executable,str(here/"probe.py"),str(cache)],check=True)
print("Pinned source, V1 layouts, target patches and static safety checks passed")
