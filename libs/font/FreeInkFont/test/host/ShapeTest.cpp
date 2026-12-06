// Host test: HarfBuzz (built HB_TINY, as the firmware would have it) shapes Telugu or Farsi, and
// FtFont draws the glyphs it gives, by glyph ID.
//
//   ShapeTest <te|fa> <font.ttf|.ttc> <out.pgm>
//
// For each sample it prints HarfBuzz's glyphs as hb-shape prints them in font units
// ([gid=cluster@x,y+advance|...]), so run_shape.sh can compare them with a full HarfBuzz's
// hb-shape on the same font; then it draws every sample, one line each, into a greyscale
// PGM at SIZE pixels, from FtFont's bitmaps placed at HarfBuzz's positions.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "FtFont.h"
#include "hb.h"
#include "hb-ot.h"

using freeink::font::FtFont;

namespace {

// One sample a line; run_shape.sh reads them from here for hb-shape, by the script's tag
const char* const TELUGU[] = {
    "తెలుగు",                       // te: Telugu
    "క్ష్మి",                         // te: a three-consonant conjunct
    "శ్రీ",                           // te: ra below, long i
    "స్త్రీ",                          // te: three stacked
    "కృష్ణుడు",                       // te: vocalic r, a conjunct, u signs
    "అమ్మ ఒడిలో పాప నిద్రపోయింది",     // te: a sentence
    nullptr,
};
const char* const FARSI[] = {
    "فارسی",                        // fa: Farsi, with Farsi yeh
    "می‌خواهم",                       // fa: a zero-width non-joiner inside the word
    "کتاب‌ها",                        // fa: keheh, and the plural after a non-joiner
    "سلام",                         // fa: lam-alef
    "بِسْمِ",                          // fa: marks above and below
    "گچ پژوهش ۱۴۰۳",                // fa: gaf, che, peh, zheh, Persian digits
    "من این کتاب را دوست دارم.",      // fa: a sentence
    nullptr,
};
const int SIZE = 40;

std::vector<uint8_t> readFile(const char* path) {
  FILE* f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "cannot open %s\n", path);
    exit(1);
  }
  fseek(f, 0, SEEK_END);
  const long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  std::vector<uint8_t> data(static_cast<size_t>(size));
  if (fread(data.data(), 1, data.size(), f) != data.size()) exit(1);
  fclose(f);
  return data;
}

// One shaping, as hb-shape --no-glyph-names prints it
std::string serialize(hb_buffer_t* buf) {
  unsigned n = 0;
  hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf, &n);
  hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &n);
  std::string out = "[";
  char item[96];
  for (unsigned i = 0; i < n; i++) {
    int len = snprintf(item, sizeof item, "%s%u=%u", i ? "|" : "", info[i].codepoint, info[i].cluster);
    if (pos[i].x_offset || pos[i].y_offset)
      len += snprintf(item + len, sizeof item - len, "@%d,%d", pos[i].x_offset, pos[i].y_offset);
    len += snprintf(item + len, sizeof item - len, "+%d", pos[i].x_advance);
    if (pos[i].y_advance) snprintf(item + len, sizeof item - len, ",%d", pos[i].y_advance);
    out += item;
  }
  return out + "]";
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 4 || (strcmp(argv[1], "te") != 0 && strcmp(argv[1], "fa") != 0)) {
    fprintf(stderr, "usage: %s <te|fa> <font> <out.pgm>\n", argv[0]);
    return 2;
  }
  const char* const* samples = strcmp(argv[1], "te") == 0 ? TELUGU : FARSI;
  int count = 0;
  while (samples[count] != nullptr) count++;
  argv++;
  std::vector<uint8_t> data = readFile(argv[1]);

  // One copy of the font, read by both, as it would be in the mapped fonts partition
  hb_blob_t* blob = hb_blob_create(reinterpret_cast<const char*>(data.data()), data.size(),
                                   HB_MEMORY_MODE_READONLY, nullptr, nullptr);
  hb_face_t* face = hb_face_create(blob, 0);
  hb_font_t* units = hb_font_create(face);              // font units, to compare with hb-shape
  hb_font_t* px = hb_font_create(face);                 // 26.6 pixels, to draw with
  hb_font_set_scale(px, SIZE * 64, SIZE * 64);

  FtFont ft;
  if (!ft.init(data.data(), data.size(), SIZE)) {
    fprintf(stderr, "FtFont couldn't open %s\n", argv[1]);
    return 1;
  }

  const int W = 900, LINE = SIZE * 2, H = LINE * count + SIZE / 2;
  std::vector<uint8_t> page(W * H, 255);
  int line = 0;
  for (int k = 0; k < count; k++) {
    const char* text = samples[k];
    hb_buffer_t* buf = hb_buffer_create();
    hb_buffer_add_utf8(buf, text, -1, 0, -1);
    hb_buffer_guess_segment_properties(buf);
    hb_shape(units, buf, nullptr, 0);
    printf("%s\n", serialize(buf).c_str());

    hb_buffer_clear_contents(buf);
    hb_buffer_add_utf8(buf, text, -1, 0, -1);
    hb_buffer_guess_segment_properties(buf);
    hb_shape(px, buf, nullptr, 0);
    unsigned n = 0;
    hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf, &n);
    hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &n);
    // HarfBuzz gives right-to-left text's glyphs in the order they are seen, left to right
    int32_t penX = 16 * 64;
    const int32_t baseline = (line * LINE + SIZE * 3 / 2) * 64;
    for (unsigned i = 0; i < n; i++) {
      const freeink::font::GlyphBitmap* g = ft.rasterizeGlyph26_6(info[i].codepoint, SIZE * 64);
      if (g && g->pixels) {
        const int x0 = (penX + pos[i].x_offset) / 64 + g->xoff;
        const int y0 = (baseline - pos[i].y_offset) / 64 + g->yoff;
        for (int y = 0; y < g->height; y++) {
          for (int x = 0; x < g->width; x++) {
            const int px_ = x0 + x, py = y0 + y;
            if (px_ < 0 || py < 0 || px_ >= W || py >= H) continue;
            const int ink = g->pixels[y * g->width + x];
            uint8_t& p = page[py * W + px_];
            p = (uint8_t)(p * (255 - ink) / 255);
          }
        }
      }
      penX += pos[i].x_advance;
    }
    hb_buffer_destroy(buf);
    line++;
  }

  FILE* out = fopen(argv[2], "wb");
  fprintf(out, "P5\n%d %d\n255\n", W, H);
  fwrite(page.data(), 1, page.size(), out);
  fclose(out);

  hb_font_destroy(px);
  hb_font_destroy(units);
  hb_face_destroy(face);
  hb_blob_destroy(blob);
  return 0;
}
