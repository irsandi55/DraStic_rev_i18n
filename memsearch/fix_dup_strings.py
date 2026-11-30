#!/usr/bin/env python3
"""aapt2 menolak <string> duplikat (mis. str_menu_saving_busy di values-es).
Hapus kemunculan ke-2 dst (hanya yang satu baris) pada universal/res/values*/strings.xml.
Hanya mengubah salinan di runner CI, bukan repo."""
import pathlib
import re
import sys

root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "universal") / "res"
pat = re.compile(r'^\s*<string\s+name="([^"]+)"')
total = 0
for f in sorted(root.glob("values*/strings.xml")):
    seen = set()
    out = []
    removed = 0
    for line in f.read_text(encoding="utf-8").splitlines(keepends=True):
        m = pat.match(line)
        if m:
            name = m.group(1)
            single_line = line.rstrip().endswith(("</string>", "/>"))
            if name in seen and single_line:
                removed += 1
                print("hapus duplikat %s: %s" % (f, name))
                continue
            seen.add(name)
        out.append(line)
    if removed:
        f.write_text("".join(out), encoding="utf-8")
        total += removed
print("total duplikat dihapus:", total)
