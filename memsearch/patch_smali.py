#!/usr/bin/env python3
"""Sisipkan pemanggilan MemSearchUi.install(this) ke akhir DraSticEmuActivity.onResume()."""
import pathlib, re, sys

root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "universal")
f = root / "smali/com/dsemu/drastic/DraSticEmuActivity.smali"
src = f.read_text(encoding="utf-8")
HOOK = "invoke-static {p0}, Lcom/dsemu/drastic/MemSearchUi;->install(Landroid/app/Activity;)V"

if HOOK in src:
    print("sudah dipatch, lewati")
    sys.exit(0)

m = re.search(r"^\.method public onResume\(\)V$.*?^\.end method$", src, re.S | re.M)
if not m:
    sys.exit("GAGAL: onResume()V tidak ditemukan di " + str(f))
body = m.group(0)
if body.count("    return-void") != 1:
    sys.exit("GAGAL: onResume punya %d return-void (diharapkan 1)" % body.count("    return-void"))
i = body.rfind("    return-void")
body = body[:i] + "    " + HOOK + "\n\n" + body[i:]
f.write_text(src[:m.start()] + body + src[m.end():], encoding="utf-8")
print("dipatch:", f)
