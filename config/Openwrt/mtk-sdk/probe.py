"""Standalone source layout and DSA path tests. No kernel or PPE access."""
import hashlib
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from preflight import SDK_URL, ETH, KERNEL, download

def source(url, path, digest):
    if not path.exists():
        download(url, path)
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(path)
    return data.decode()

with TemporaryDirectory() as tmp:
    root = Path(tmp)
    cache = Path(sys.argv[1]) if len(sys.argv) > 1 else root
    sdk = source(f"{SDK_URL}/files-6.12/{ETH}mtk_hnat/hnat.h", cache / "hnat.h",
                 "9639f7e361ebd3c87a3c24fdeb5d6a31abf7726027a4e7c9153f1a36147b7aff")
    net = source(f"https://raw.githubusercontent.com/gregkh/linux/{KERNEL}/include/linux/netdevice.h",
                 cache / "netdevice.h", "6c2ec9c41ed4eb97b705d52f573cee987ed9e99374e70b71db4d496a2b174bbf")
    code = """
typedef unsigned int u32;
typedef unsigned short u16, __be16;
typedef unsigned char u8;
#define ETH_ALEN 6
#define __packed __attribute__((packed))
struct net_device { int dummy; };
"""
    code += sdk[sdk.index("#if defined(CONFIG_MEDIATEK_NETSYS_V3)"):sdk.index("struct mib_entry {")]
    code += net[net.index("enum net_device_path_type {"):net.index("struct net_device_path_ctx {")]
    code += """
#define MTK_RXD4_FOE_ENTRY 0x3fffU
#define MTK_RXD4_PPE_CPU_REASON (31U << 14)
#define RX_DMA_GET_SPORT(x) (((x) >> 19) & 7)
#define RX_DMA_SPECIAL_TAG (1U << 22)
"""
    for name in ("wired.c", "rx_policy.h", "lifecycle.h", "cases.h"):
        code += Path(__file__).with_name(name).read_text()
    code += """
_Static_assert(MAX_PPE_NUM == 1 && sizeof(struct foe_entry) == 80, "NETSYS V1");
#define CHECK(member, offset) _Static_assert(__builtin_offsetof(struct foe_entry, ipv4_hnapt.member) == offset, #member)
CHECK(sip, 4);
CHECK(info_blk2, 16);
CHECK(new_sip, 20);
CHECK(vlan1, 44);
CHECK(sp_tag, 46);
CHECK(smac_lo, 62);
int main(void) {
    struct net_device user = {0}, mac = {0};
    struct net_device_path_stack s = {.num_paths = 2, .path = {
        {.type = DEV_PATH_DSA, .dev = &user},
        {.type = DEV_PATH_ETHERNET, .dev = &mac}}};
    for (int i = -1; i <= 6; i++) {
        s.path[0].dsa.port = i;
        if (r3g_wired_port(&s, &mac) != (i >= 1 && i <= 3 ? i : 0))
            return 1;
    }
    s.path[0].dsa.port = 1;
    if (r3g_wired_port(&s, &user)) return 2;
    s.num_paths = 3;
    if (r3g_wired_port(&s, &mac)) return 3;
    s.num_paths = 2;
    s.path[0].type = DEV_PATH_BRIDGE;
    if (r3g_wired_port(&s, &mac)) return 4;
    for (int in = -1; in <= 7; in++)
        for (int out = -1; out <= 7; out++) {
            int valid = (in == 1 && out >= 2 && out <= 3) ||
                        (out == 1 && in >= 2 && in <= 3);
            if (r3g_candidate(2, 2, in, out) != valid ||
                r3g_candidate(2, 3, in, out) ||
                r3g_candidate(3, 3, in, out) ||
                r3g_candidate(2, 4, in, out)) return 18;
        }
    struct r3g_slot slot = {0};
    if (!r3g_record(&slot, 11, 2, 2, 1) ||
        r3g_record(&slot, 11, 2, 2, 1) ||
        r3g_record(&slot, 12, 2, 2, 2) ||
        r3g_forget(&slot, 12) || !slot.live ||
        !r3g_forget(&slot, 11) || r3g_forget(&slot, 11)) return 19;
    if (r3g_record(&slot, 11, 2, 4, 1) ||
        r3g_record(&slot, 11, 3, 3, 1) ||
        r3g_record(&slot, 11, 4, 4, 0) ||
        r3g_record(&slot, 11, 4, 4, 4) ||
        !r3g_record(&slot, 11, 4, 4, 3)) return 20;
    struct net_device bridge = {0};
    return r3g_cases(&bridge, &user, &mac);
}
"""
    unit = root / "probe.c"
    unit.write_text(code)
    flags = ["-I", str(Path(__file__).resolve().parent), "-std=gnu11", "-Wall", "-Werror", str(unit)]
    subprocess.run(["gcc", *flags, "-o", root / "test"], check=True)
    subprocess.run([root / "test"], check=True)
    print("Host: V1 FOE offsets and DSA, bridge, RX, reset and flow lifecycle cases passed", flush=True)
