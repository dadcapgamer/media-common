#!/bin/sh
# LiveArea art for a Astro media app, rendered by Astro and converted to the 8-bit PNGs the Vita
# shell requires:
#   media-common/tools/make_livearea.sh music Mixtape "Your music, on the go" 1 ../Mixtape/sce_sys
set -e
here="$(cd "$(dirname "$0")" && pwd)"
kind=$1; name=$2; tag=$3; accent=$4; out=$(cd "$5" && pwd)
cmake -S "$here" -B "$here/build" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$here/build" -j8 >/dev/null
tmp=$(mktemp -d)
(cd "$here/../../astro" && "$here/build/mc_livearea" "$kind" "$name" "$tag" "$accent" "$tmp")
mkdir -p "$out/livearea/contents"
pal() { ffmpeg -loglevel error -y -i "$1" -vf "crop=$3:$4:0:0,split[a][b];[a]palettegen=max_colors=256:stats_mode=full[p];[b][p]paletteuse=dither=sierra2_4a" -pix_fmt pal8 "$2"; }
pal "$tmp/icon.png" "$out/icon0.png" 128 128
pal "$tmp/bg.png" "$out/livearea/contents/bg.png" 840 500
pal "$tmp/startup.png" "$out/livearea/contents/startup.png" 280 158
cat > "$out/livearea/contents/template.xml" <<XML
<?xml version="1.0" encoding="utf-8"?>

<livearea style="a1" format-ver="01.00" content-rev="1">
	<livearea-background>
		<image>bg.png</image>
	</livearea-background>

	<gate>
		<startup-image>startup.png</startup-image>
	</gate>
</livearea>
XML
rm -rf "$tmp"
echo "LiveArea art in $out"
