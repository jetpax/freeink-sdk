#!/bin/sh
# HarfBuzz, built HB_TINY as the firmware would have it, shaping Telugu or Farsi: its glyphs must
# be a full HarfBuzz's (hb-shape, on PATH), and FtFont draws them into a picture to look at.
#
#   run_shape.sh <te|fa> <font> [out.png]
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
FONT_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
SCRIPT=$1
FONT=$2
OUT=${3:-$SCRIPT_DIR/shape-$SCRIPT.png}
BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/freeink-font-shape-test.XXXXXX")
trap 'rm -rf "$BUILD_DIR"' EXIT HUP INT TERM

# The firmware's FreeType options, and CFF outlines, which the Mac's Telugu fonts have (the
# firmware has no CFF: a board reads TrueType, such as Noto Serif Telugu or Noto Naskh Arabic)
DEFINES="-DFREEINK_FREETYPE=1 -DFREEINK_FONT_ENABLE_AUTOHINT=1 -DFREEINK_FONT_ENABLE_NATIVE_HINTING=1 -DFREEINK_FONT_ENABLE_MONOCHROME=1 -DFREEINK_FONT_ENABLE_CFF=1"
INCLUDES="-I$FONT_ROOT/include -I$FONT_ROOT/third_party/freetype/include -I$FONT_ROOT/third_party/stb -I$FONT_ROOT/third_party/harfbuzz/src"
for source in "$FONT_ROOT"/src/freetype/*.c; do
  # shellcheck disable=SC2086
  cc -std=c11 -O1 $DEFINES $INCLUDES -c "$source" -o "$BUILD_DIR/$(basename "$source" .c).o"
done
# shellcheck disable=SC2086
c++ -std=c++17 -O1 -fno-exceptions -fno-rtti -I"$FONT_ROOT/include" -I"$FONT_ROOT/third_party/harfbuzz/src" \
  -c "$FONT_ROOT/src/harfbuzz/hb_tiny.cc" -o "$BUILD_DIR/harfbuzz.o"
# shellcheck disable=SC2086
c++ -std=c++17 -O1 $DEFINES $INCLUDES \
  "$FONT_ROOT/src/FtFont.cpp" "$FONT_ROOT/src/FontAlloc.c" "$FONT_ROOT/src/Gsub.cpp" "$FONT_ROOT/src/Gpos.cpp" \
  "$SCRIPT_DIR/ShapeTest.cpp" "$BUILD_DIR"/ft_*.o "$BUILD_DIR/harfbuzz.o" \
  -o "$BUILD_DIR/shape-test"

"$BUILD_DIR/shape-test" "$SCRIPT" "$FONT" "$BUILD_DIR/out.pgm" > "$BUILD_DIR/ours.txt"

# The same samples through a full HarfBuzz: the lines of the script's own list
sed -n "s|^    \"\([^\"]*\)\", *// $SCRIPT: .*|\1|p" "$SCRIPT_DIR/ShapeTest.cpp" | while IFS= read -r text; do
  LC_ALL=en_US.UTF-8 hb-shape --no-glyph-names --utf8-clusters "$FONT" "$text"
done > "$BUILD_DIR/theirs.txt"

if diff "$BUILD_DIR/theirs.txt" "$BUILD_DIR/ours.txt"; then
  echo "HB_TINY shapes $(wc -l < "$BUILD_DIR/ours.txt" | tr -d ' ') $SCRIPT samples as hb-shape does"
else
  echo "HB_TINY's shaping differs from hb-shape's (above: < hb-shape, > ours)"
  exit 1
fi

python3 - "$BUILD_DIR/out.pgm" "$OUT" <<'EOF'
import struct, sys, zlib
data = open(sys.argv[1], "rb").read()
head, rest = data.split(b"\n", 1)
dims, rest = rest.split(b"\n", 1)
_, pixels = rest.split(b"\n", 1)
w, h = map(int, dims.split())
raw = b"".join(b"\0" + pixels[y * w:(y + 1) * w] for y in range(h))
def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)) + \
      chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
open(sys.argv[2], "wb").write(png)
EOF
echo "drawn by FtFont: $OUT"
