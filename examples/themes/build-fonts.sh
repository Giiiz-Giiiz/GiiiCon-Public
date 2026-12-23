#!/usr/bin/env bash
# Regenerates the sample themes' fonts from the pinned Shinonome package (as assets/fonts/build.sh).
set -euo pipefail
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
(cd "$work" && apt-get download xfonts-shinonome=1:0.9.11-7)
deb=$(ls "$work"/xfonts-shinonome_*.deb)
echo "c6676d4ac021bb055b1cf1b7cfc5ec00746407674ede2a63775d7b604d7a1d0e  $deb" | sha256sum -c -
dpkg-deb -x "$deb" "$work/x"
for f in shnm8x16a shnmk16 shnm6x12ab shnmk12b; do
    zcat "$work/x/usr/share/fonts/X11/misc/$f.pcf.gz" > "$work/$f.pcf"
    pcf2bdf -o "$work/$f.bdf" "$work/$f.pcf"
done
uv run --project ../../tools giii font --bdf "$work/shnm8x16a.bdf" --bdf "$work/shnmk16.bdf" \
    --subset jis1 --out large/fonts/giii-16.gft
uv run --project ../../tools giii font --bdf "$work/shnm6x12ab.bdf" --bdf "$work/shnmk12b.bdf" \
    --subset jis1 --out retro/fonts/giii-12b.gft
sha256sum large/fonts/giii-16.gft retro/fonts/giii-12b.gft
