#!/bin/bash
# Extract the firmware and PHY data b43-lcn40 needs from your own copy of Broadcom's
# wlc_hybrid.o_shipped (broadcom-wl-dkms 6.30.223.271).
# Usage: extract-firmware.sh <wlc_hybrid.o_shipped> <output dir>
# Writes <output dir>/b43/{ucode33_lcn40,lcn400initvals33,lcn400bsinitvals33,lcn40phy_rev3}.fw
# The result is Broadcom's data: for your own hardware only, never redistribute it.
set -euo pipefail

[ $# -eq 2 ] || { sed -n '2,6p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
WL=$1; OUT=$2
HERE=$(cd "$(dirname "$0")" && pwd)
WL_MD5=6889dbd24abf8006de5cc6eddd138518

for c in python3 readelf md5sum; do
	command -v "$c" >/dev/null || { echo "missing tool: $c" >&2; exit 1; }
done
[ -f "$WL" ] || { echo "no such file: $WL" >&2; exit 1; }

got=$(md5sum "$WL" | cut -d' ' -f1)
if [ "$got" != "$WL_MD5" ]; then
	echo "warning: MD5 of $WL is $got, expected $WL_MD5 (broadcom-wl-dkms 6.30.223.271)." >&2
	echo "         Other versions are not supported and the result is likely wrong." >&2
	[ "${FORCE:-0}" = 1 ] || { echo "         Set FORCE=1 to go on anyway." >&2; exit 1; }
fi

mkdir -p "$OUT/b43"
python3 -I "$HERE/extraer_ucode_lcn40.py" "$WL" "$OUT"
python3 -I "$HERE/extraer_phy_lcn40.py" "$WL" "$HERE/catalogo-listas-wl-6.30.223.271.tsv" \
	"$OUT/b43/lcn40phy_rev3.fw"
echo
ls -l "$OUT/b43"
