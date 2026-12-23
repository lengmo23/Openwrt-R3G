"""Extract the pinned SDK V1 layout and the native 6.12 entry encoder for v1_test.c.

Usage: v1_gen.py <sdk hnat.h> <dir with native mtk_ppe.[ch], mtk_eth_soc.h> <outdir>
"""
from pathlib import Path
import re
import sys

def cut(text, start, end):
    i = text.index(start)
    return text[i:text.index(end, i) + len(end)]

hnat, native, out = Path(sys.argv[1]).read_text(), Path(sys.argv[2]), Path(sys.argv[3])
ports = cut(hnat, "/*PSE Ports*/", "#define NR_DISCARD 7\n")
regs = [m[0] for m in re.finditer(r"^#define (?:PPE_(?:GLO_CFG|TB_CFG|CAH_CTRL)|GDMA1_FWD_CFG|GDM_\w+_MASK|"
                                  r"CAH_EN|CAH_X_MODE|SCAN_MODE|BITS_GDM_\w+) (?:.*\\\n)*.*$", hnat, re.M)]
(out/"gen.h").write_text("\n".join([ports, *regs, cut(hnat, "enum FoeEntryState {", "};"),
    cut(hnat, "enum FoeIpAct {", "};"),
    hnat[hnat.index("#if defined(CONFIG_MEDIATEK_NETSYS_V3)"):hnat.index("struct mib_entry {")]]) + "\n")

ppe_h, ppe_c, soc_h = [(native/n).read_text() for n in ["mtk_ppe.h", "mtk_ppe.c", "mtk_eth_soc.h"]]
code = ppe_h[ppe_h.index("#define MTK_FOE_IB1_UNBIND_TIMESTAMP"):ppe_h.index("#define MTK_FOE_ENTRY_V1_SIZE")]
code += cut(ppe_h, "struct mtk_foe_entry {", "\n};\n")
code += cut(ppe_h, "enum {\n\tMTK_PPE_CPU_REASON", "};\n") if "enum {\n\tMTK_PPE_CPU_REASON" in ppe_h else ""
code += soc_h[soc_h.index("static inline u32 mtk_get_ib1_ts_mask("):
              soc_h.index("}\n", soc_h.index("static inline u32 mtk_get_ib2_multicast_mask(")) + 2]
code += "static inline struct mtk_foe_mac_info *\n" + cut(ppe_c, "mtk_foe_entry_l2(struct", "\n}\n")
for fn in ["prepare", "set_ipv4_tuple", "set_ipv6_tuple", "set_pppoe", "set_dsa"]:
    code += "static " + cut(ppe_c, "int mtk_foe_entry_%s(" % fn, "\n}\n")
code += "\n".join(re.findall(r"^#define MTK_PPE_(?:ENTRIES|HASH)\w*\s.*$", ppe_h, re.M)) + "\n"
code += cut(ppe_c, "static u32 mtk_ppe_hash_entry(", "\n}\n")
(out/"native.h").write_text(code)
