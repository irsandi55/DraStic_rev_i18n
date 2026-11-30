#!/bin/bash
# Pakai: inject_dex.sh app.apk classes.dex  -> tambah dex sebagai classes(N+1).dex
set -euo pipefail
APK="$(realpath "$1")"; DEX="$(realpath "$2")"
n=$(unzip -Z1 "$APK" | grep -cE '^classes[0-9]*\.dex$' || true)
[ "$n" -ge 1 ] || { echo "APK tidak punya classes.dex"; exit 1; }
name="classes$((n+1)).dex"
tmp="$(mktemp -d)"; cp "$DEX" "$tmp/$name"
(cd "$tmp" && zip -q "$APK" "$name")
echo "ditambahkan $name ke $(basename "$APK")"
