#!/bin/sh
# A Telugu chapter, a Farsi one and a Hebrew one laid out and drawn with FtFont faces that shape
# with HarfBuzz (FREEINK_FONT_HARFBUZZ, built HB_TINY as the firmware has it), as test_shaping.cpp
# checks. The fonts are TrueType, as a board reads, such as Noto Sans Telugu, Vazirmatn and Noto
# Sans Hebrew (all OFL):
#
#   run_shaping.sh <telugu font> <farsi font> <hebrew font> [out dir]
#
# Each chapter's first page is left in the out dir as a PNG to look at, and a page with a word
# broken before its dash, in Telugu and in Farsi.
set -eu

cd "$(dirname "$0")"
TELUGU=$1
FARSI=$2
HEBREW=$3
OUT=${4:-$(pwd)}
FONT_ROOT=../../../../font/FreeInkFont
BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/freeinkbook-shaping.XXXXXX")
trap 'rm -rf "$BUILD_DIR"' EXIT HUP INT TERM

# --- the book ----------------------------------------------------------------
python3 - "$BUILD_DIR/shaping.epub" <<'EOF'
import sys, zipfile
te = """<?xml version="1.0" encoding="UTF-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" lang="te"><head><title>తెలుగు</title></head><body>
<h1>తెలుగు కథ</h1>
<p>అనగనగా ఒక ఊరిలో ఒక రాజు ఉండేవాడు. ఆ రాజుకు ఏడుగురు కొడుకులు. ఒక రోజు ఏడుగురూ వేటకు వెళ్ళి ఏడు చేపలు తెచ్చారు.
ఆ చేపలను ఎండబెట్టారు. ఒక చేప ఎండలేదు. శ్రీ కృష్ణుడు, స్త్రీ, క్ష్మి, ద్రాక్ష వంటి సంయుక్తాక్షరాలు కూడా ఉన్నాయి.</p>
<p>ఈ పుస్తకం <b>CalmPilot</b> లో 2026 సంవత్సరంలో చదవబడింది. <b>అమ్మ ఒడిలో పాప నిద్రపోయింది.</b></p>
</body></html>"""
fa = """<?xml version="1.0" encoding="UTF-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" lang="fa" dir="rtl"><head><title>فارسی</title></head><body>
<h1>داستان فارسی</h1>
<p>من این کتاب را دوست دارم. می‌خواهم کتاب‌ها را بخوانم و در سال ۱۴۰۳ کتاب‌خانه‌ای بسازم.
گچ، پژوهش، چراغ و ژاله واژه‌هایی با حروف ویژهٔ فارسی‌اند (پ، چ، ژ، گ).</p>
<p>این کتاب با <b>CalmPilot</b> و فایل EPUB خوانده شد. <b>سلام بر شما!</b> بِسْمِ اللّٰه.</p>
</body></html>"""
he = """<?xml version="1.0" encoding="UTF-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" lang="he" dir="rtl"><head><title>עברית</title></head><body>
<h1>סיפור בעברית</h1>
<p>אני אוהב לקרוא ספרים. בשנת 2026 קראתי את הספר הזה ב־CalmPilot, קובץ EPUB קטן.
"שלום", אמרה הילדה, והלכה הביתה (לאט לאט) עם 3 חברות.</p>
<p>בְּרֵאשִׁית בָּרָא אֱלֹהִים אֵת הַשָּׁמַיִם וְאֵת הָאָרֶץ. <b>שלום עליכם!</b></p>
</body></html>"""
opf = """<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="uid">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:identifier id="uid">urn:uuid:freeinkbook-shaping</dc:identifier>
    <dc:title>Shaping</dc:title><dc:language>te</dc:language>
  </metadata>
  <manifest>
    <item id="te" href="te.xhtml" media-type="application/xhtml+xml"/>
    <item id="fa" href="fa.xhtml" media-type="application/xhtml+xml"/>
    <item id="he" href="he.xhtml" media-type="application/xhtml+xml"/>
  </manifest>
  <spine><itemref idref="te"/><itemref idref="fa"/><itemref idref="he"/></spine>
</package>"""
container = """<?xml version="1.0"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>"""
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr("mimetype", "application/epub+zip", compress_type=zipfile.ZIP_STORED)
    z.writestr("META-INF/container.xml", container, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("OEBPS/content.opf", opf, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("OEBPS/te.xhtml", te, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("OEBPS/fa.xhtml", fa, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("OEBPS/he.xhtml", he, compress_type=zipfile.ZIP_DEFLATED)
EOF

# --- build -------------------------------------------------------------------
mkdir -p "$BUILD_DIR/obj"
INCLUDES="-I../../include -I../../third_party/expat -I../../third_party/miniz -I../../third_party/libunibreak \
  -I../../third_party/pngle -I../../third_party/tjpgd -I../../third_party/stb -I$FONT_ROOT/include \
  -I$FONT_ROOT/third_party/stb -I$FONT_ROOT/third_party/freetype/include -I$FONT_ROOT/third_party/harfbuzz/src"
DEFINES="-DFREEINK_FREETYPE=1 -DFREEINK_FONT_ENABLE_AUTOHINT=1 -DFREEINK_FONT_ENABLE_NATIVE_HINTING=1 \
  -DFREEINK_FONT_ENABLE_MONOCHROME=1 -DFREEINK_FONT_HARFBUZZ=1"
for src in miniz_impl expat_xmlparse expat_xmlrole expat_xmltok unibreak_impl pngle_impl tjpgd_impl; do
  # shellcheck disable=SC2086
  cc -O1 -std=c99 $INCLUDES -c "../../src/vendor/$src.c" -o "$BUILD_DIR/obj/$src.o"
done
for source in "$FONT_ROOT"/src/freetype/*.c; do
  # shellcheck disable=SC2086
  cc -std=c11 -O1 $DEFINES $INCLUDES -c "$source" -o "$BUILD_DIR/obj/$(basename "$source" .c).o"
done
cc -std=c11 -O1 -I"$FONT_ROOT/include" -c "$FONT_ROOT/src/FontAlloc.c" -o "$BUILD_DIR/obj/FontAlloc.o"
c++ -std=c++17 -O1 -fno-exceptions -fno-rtti -I"$FONT_ROOT/include" -I"$FONT_ROOT/third_party/harfbuzz/src" \
  -c "$FONT_ROOT/src/harfbuzz/hb_tiny.cc" -o "$BUILD_DIR/obj/harfbuzz.o"
# shellcheck disable=SC2086
c++ -std=c++17 -O1 -Wall -Wextra -Werror $DEFINES $INCLUDES \
  ../../src/FreeInkBook.cpp ../../src/BookCatalog.cpp ../../src/epub/ZipCatalog.cpp ../../src/epub/XmlSax.cpp \
  ../../src/epub/PackageParsers.cpp ../../src/epub/ImageProbe.cpp ../../src/text/EntityFilter.cpp \
  ../../src/text/Hyphenator.cpp ../../src/css/Css.cpp ../../src/layout/ChapterLayout.cpp \
  ../../src/cache/PageCache.cpp ../../src/render/ImageRenderer.cpp ../../src/render/PageRenderer.cpp \
  "$FONT_ROOT/src/TtfFont.cpp" "$FONT_ROOT/src/FtFont.cpp" "$FONT_ROOT/src/Gsub.cpp" "$FONT_ROOT/src/Gpos.cpp" \
  test_shaping.cpp "$BUILD_DIR"/obj/*.o -o "$BUILD_DIR/test_shaping"

# --- run ---------------------------------------------------------------------
STATUS=0
"$BUILD_DIR/test_shaping" "$BUILD_DIR/shaping.epub" "$TELUGU" "$FARSI" "$HEBREW" ../fixtures/fonts/DejaVuSans.ttf "$BUILD_DIR" ||
  STATUS=$?
for script in te fa he titles dash-te dash-fa; do
  python3 - "$BUILD_DIR/$script.pgm" "$OUT/shaping-$script.png" <<'EOF'
import struct, sys, zlib
data = open(sys.argv[1], "rb").read()
_, dims, _, pixels = data.split(b"\n", 3)
w, h = map(int, dims.split())
raw = b"".join(b"\0" + pixels[y * w:(y + 1) * w] for y in range(h))
def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
open(sys.argv[2], "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)) +
                              chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
EOF
  echo "drawn: $OUT/shaping-$script.png"
done
exit $STATUS
