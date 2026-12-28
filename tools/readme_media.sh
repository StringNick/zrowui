#!/bin/sh
# The moving pictures of README.md, in assets/readme. Everything in them is drawn by zrowui: app/promo_film films app/showcase_reel.
#   tools/readme_media.sh            all of them
#   tools/readme_media.sh rows kits  only these
# Needs a Mac with Metal, ffmpeg with libwebp, and Blood in PATH. They are in git, so keep them small: every full clone of the repository brings them.
set -eu
cd "$(dirname "$0")/.."

# name | film | from | seconds | width | frames a second | quality
LIST='
banner|banner|0|12|1280|12|62
studio|post-studio|3.0|9.6|960|15|58
code|code|0.9|7.1|960|12|72
shaders|post-shaders|3.1|6.9|640|15|60
motion|post-motion|3.0|6.0|640|15|58
kits|post-kits|3.0|6.6|640|12|58
rows|post-rows|3.0|4.8|640|15|52
pocket|post-pocket|3.2|3.4|640|15|58
agent|post-agent|3.0|8.6|640|10|58
fuzz|post-fuzz|3.0|6.2|640|12|58
measure|post-measure|3.0|5.0|640|10|58
update|post-update|3.0|5.2|640|12|58
film|launch|40.4|8.0|640|15|58
'

if [ "${1:-}" = --one ]; then
  row=$(printf '%s\n' "$LIST" | grep "^$2|") || { echo "readme_media: no picture '$2'" >&2; exit 1; }
  IFS='|' read -r name film from seconds width fps quality <<END
$row
END
  target/promo_film --film "$film" --reel target/showcase_reel --draft --scale 1 --out "$3/$name.mp4" >/dev/null
  ffmpeg -v error -y -ss "$from" -t "$seconds" -i "$3/$name.mp4" -an -vf "fps=$fps,scale=$width:-2:flags=lanczos" \
    -c:v libwebp_anim -quality "$quality" -compression_level 6 -loop 0 "assets/readme/$name.webp"
  printf '%8d  %s\n' "$(wc -c < "assets/readme/$name.webp")" "$name"
  exit 0
fi

blood build app/showcase_reel --release -o target/showcase_reel
blood build app/promo_film --release -o target/promo_film
mkdir -p assets/readme
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM
[ $# -gt 0 ] || set -- $(printf '%s\n' "$LIST" | cut -d '|' -f 1)
printf '%s\n' "$@" | xargs -P 4 -I NAME sh tools/readme_media.sh --one NAME "$tmp"
