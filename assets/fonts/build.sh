#!/usr/bin/env bash
# Regenerates giii-12.gft from the pinned Debian package (needs apt-get download + pcf2bdf).
set -euo pipefail
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
(cd "$work" && apt-get download xfonts-shinonome=1:0.9.11-7)
deb=$(ls "$work"/xfonts-shinonome_*.deb)
echo "c6676d4ac021bb055b1cf1b7cfc5ec00746407674ede2a63775d7b604d7a1d0e  $deb" | sha256sum -c -
dpkg-deb -x "$deb" "$work/x"
for f in shnm6x12a shnmk12; do
    zcat "$work/x/usr/share/fonts/X11/misc/$f.pcf.gz" > "$work/$f.pcf"
    pcf2bdf -o "$work/$f.bdf" "$work/$f.pcf"
done
uv run --project ../../tools giii font --bdf "$work/shnm6x12a.bdf" --bdf "$work/shnmk12.bdf" \
    --subset jis1 --out giii-12.gft
sha256sum giii-12.gft
