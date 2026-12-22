#pragma once

// FreeInk SDK — a line of text in any script, drawn or measured (FreeInkFont).
//
// For a host's own lines, such as a title or a label, set in a FontChain: its first face for the
// letters it has, the others for the rest (a Persian title in an interface set in a Latin face
// takes its letters from a Persian one). The line is split into runs of one direction
// (Bidi.h), put in the order they are seen, and each drawn left to right: a run of a script
// whose letters take their shape from each other (needsShaping) shaped whole by the face that
// has it (FontChain::shape, drawGlyphs), any other a letter at a time, each from the face that
// has it, mirrored in a right-to-left run. A line of plain ASCII is just drawn.
//
//   int32_t end = drawLine(chain, x, baseline, text, len, sizePx, lay);   // lay as drawText's
//   int32_t w = lineWidth(chain, text, len, sizePx);                     // the same, measured
//
// A line too long for its fixed buffers (kLineBytes, kLineRuns) is drawn as drawText would,
// in the order its bytes are in.

#include <stdint.h>

#include "Bidi.h"
#include "DrawText.h"
#include "Pen.h"
#include "TtfFont.h"

namespace freeink {
namespace font {

namespace textline {

constexpr uint32_t kLineBytes = 512;
constexpr uint32_t kLineRuns = 32;
constexpr uint32_t kLineGlyphs = 128;

// The codepoint that ends at `at` in UTF-8 text, moving `at` back to where it starts
inline uint32_t prevCodepoint(const char* text, uint32_t len, uint32_t& at) {
  uint32_t from = at - 1;
  while (from > 0 && at - from < 4 && (static_cast<uint8_t>(text[from]) & 0xC0) == 0x80) --from;
  uint32_t i = from;
  const uint32_t cp = nextCodepoint(text, len, i);
  at = from;
  return cp;
}

// Codepoints from `text`, forwards or backwards (mirrored), placed by the chain's metrics and
// drawn by the face that has each; the pen moves on
template <bool kDraw, typename Lay>
inline void layLetters(FontChain& chain, Pen& pen, int32_t baseline, const char* text, uint32_t len,
                       uint16_t sizePx, bool backwards, Lay& lay) {
  uint32_t prev = 0;
  uint32_t at = backwards ? len : 0;
  while (backwards ? at > 0 : at < len) {
    const uint32_t cp = backwards ? bidiMirror(prevCodepoint(text, len, at)) : nextCodepoint(text, len, at);
    const int32_t gx = pen.place(chain, prev, cp, sizePx);
    if (kDraw) {
      RasterFont* face = chain.fontFor(cp);
      const GlyphBitmap* glyph = face != nullptr ? face->rasterize(cp, sizePx) : nullptr;
      if (glyph != nullptr && glyph->pixels != nullptr) lay(*glyph, gx + glyph->xoff, baseline + glyph->yoff);
    }
    pen.pass(chain, cp, sizePx);
    prev = cp;
  }
}

// A run shaped whole, from the pen on; false if no face shapes it (it is laid a letter at a time).
// Its own function always, for its 2 KB: folded into its caller, every line held them while its
// letters were drawn, and FreeType's 5 KB on top ran over a 16 KB task's stack.
template <bool kDraw, typename Lay>
[[gnu::noinline]] bool layShaped(FontChain& chain, Pen& pen, int32_t baseline, const char* text, uint32_t len,
                      uint16_t sizePx, bool rtl, Lay& lay) {
  ShapedGlyph glyphs[kLineGlyphs];
  uint8_t index = 0;
  const int32_t n = chain.shape(text, len, sizePx, 0, rtl, glyphs, kLineGlyphs, &index);
  if (n < 0 || n > static_cast<int32_t>(kLineGlyphs)) return false;
  RasterFont* face = chain.face(index);
  if (face == nullptr) return false;
  int32_t at = pen.at26_6();
  for (int32_t i = 0; i < n; ++i) {
    const ShapedGlyph& g = glyphs[i];
    if (kDraw && g.glyph != 0) {
      const GlyphBitmap* bitmap = face->rasterizeGlyph(g.glyph, sizePx);
      if (bitmap != nullptr && bitmap->pixels != nullptr) {
        lay(*bitmap, pixels26_6(at + g.dx) + bitmap->xoff, baseline - pixels26_6(g.dy) + bitmap->yoff);
      }
    }
    at += g.advance;
  }
  pen.pass26_6(at - pen.at26_6());
  return true;
}

// A line that isn't plain ASCII, of kLineBytes at most. Not folded in either, for its 1 KB
template <bool kDraw, typename Lay>
[[gnu::noinline]] int32_t layRuns(FontChain& chain, int32_t x, int32_t baseline, const char* text, uint32_t len,
                                  uint16_t sizePx, Lay& lay) {
  Pen pen(x);
  // Runs of one level, each shaped or not
  uint8_t levels[kLineBytes];
  bidiLevels(text, len, levels);
  uint32_t start[kLineRuns], end[kLineRuns];
  uint8_t level[kLineRuns];
  bool shaped[kLineRuns];
  uint32_t runs = 0;
  for (uint32_t at = 0; at < len;) {
    const uint32_t from = at;
    bool shape = false;
    while (at < len && levels[at] == levels[from]) {
      if (needsShaping(nextCodepoint(text, len, at))) shape = true;
    }
    if (runs == kLineRuns) {
      // More runs than there is room for: the rest as one, in the order it is in
      end[runs - 1] = len;
      break;
    }
    start[runs] = from;
    end[runs] = at;
    level[runs] = levels[from];
    shaped[runs] = shape;
    ++runs;
  }

  // The order they are seen in (UAX #9 L2): from the highest level down to 1, each stretch of
  // runs at that level or above reversed
  uint8_t order[kLineRuns];
  uint8_t top = 0;
  for (uint32_t r = 0; r < runs; ++r) {
    order[r] = static_cast<uint8_t>(r);
    if (level[r] > top) top = level[r];
  }
  for (uint8_t lv = top; lv >= 1; --lv) {
    for (uint32_t r = 0; r < runs;) {
      if (level[order[r]] < lv) {
        ++r;
        continue;
      }
      uint32_t e = r;
      while (e < runs && level[order[e]] >= lv) ++e;
      for (uint32_t a = r, b = e - 1; a < b; ++a, --b) {
        const uint8_t t = order[a];
        order[a] = order[b];
        order[b] = t;
      }
      r = e;
    }
  }

  for (uint32_t v = 0; v < runs; ++v) {
    const uint32_t r = order[v];
    const bool rtl = (level[r] & 1) != 0;
    const char* run = text + start[r];
    const uint32_t runLen = end[r] - start[r];
    if (shaped[r] && layShaped<kDraw>(chain, pen, baseline, run, runLen, sizePx, rtl, lay)) continue;
    layLetters<kDraw>(chain, pen, baseline, run, runLen, sizePx, rtl, lay);
  }
  return pen.x();
}

template <bool kDraw, typename Lay>
inline int32_t layLine(FontChain& chain, int32_t x, int32_t baseline, const char* text, uint32_t len,
                       uint16_t sizePx, Lay& lay) {
  bool plain = len == 0 || len > kLineBytes;
  for (uint32_t i = 0; i < len && !plain; ++i) {
    if (static_cast<uint8_t>(text[i]) >= 0x80) break;
    if (i + 1 == len) plain = true;     // all ASCII: as it is
  }
  if (!plain) return layRuns<kDraw>(chain, x, baseline, text, len, sizePx, lay);
  if (kDraw) {
    return drawText(chain, x, baseline, text, len, sizePx, 0,
                    [&chain](uint32_t cp, int*) { return chain.fontFor(cp); }, lay);
  }
  Pen pen(x);
  layLetters<false>(chain, pen, baseline, text, len, sizePx, false, lay);
  return pen.x();
}

}  // namespace textline

// The line drawn from x on the baseline, each glyph handed to `lay` as drawText hands it; the
// pen's end, in whole pixels
template <typename Lay>
inline int32_t drawLine(FontChain& chain, int32_t x, int32_t baseline, const char* text, uint32_t len,
                        uint16_t sizePx, Lay lay) {
  return textline::layLine<true>(chain, x, baseline, text, len, sizePx, lay);
}

// How wide the line is drawn, in whole pixels
inline int32_t lineWidth(FontChain& chain, const char* text, uint32_t len, uint16_t sizePx) {
  auto none = [](const GlyphBitmap&, int32_t, int32_t) {};
  return textline::layLine<false>(chain, 0, 0, text, len, sizePx, none);
}

}  // namespace font
}  // namespace freeink
