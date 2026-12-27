#pragma once

// FreeInk SDK — standalone font metrics + rasterization interface (FreeInkFont).
//
// A font engine decoupled from any layout/book code: any consumer (a book
// renderer, a UI toolkit, or third-party firmware such as CrossPoint) can
// measure and rasterize real fonts without pulling in an EPUB engine.
// FreeInkBook re-exports these types under its historical freeink::book names
// (BookFont == Font, RenderFont == RasterFont) — see FreeInkBook/BookFont.h.
//
// `Font` is metrics-only (advance/lineHeight/ascent/kerning/ligature/covers) so
// a layout engine can run host-side with no font files. `RasterFont` adds
// on-demand glyph rasterization. Sizes are pixels; style flags travel with each
// text run so bold/italic variants can report different advances.

#include <stdint.h>

namespace freeink {
namespace font {

// Per-run style bits, kept small enough to live in every page text run. The
// top three are the run's family: 0 the reader's font, 1 to 7 one of a book's
// own (a FontChain's faces added with that family), so a run keeps its family
// wherever its style goes, page caches included.
enum StyleFlags : uint8_t {
  StyleNone = 0,
  StyleBold = 1u << 0,
  StyleItalic = 1u << 1,
  StyleUnderline = 1u << 2,
  StyleSuperscript = 1u << 3,
  StyleSubscript = 1u << 4,
  StyleFamilyMask = 0xE0,
};
constexpr uint8_t StyleFamilyShift = 5;

struct GlyphBitmap {
  const uint8_t* pixels;  // w*h, 8-bit coverage (0 = transparent)
  uint16_t width;
  uint16_t height;
  int16_t xoff;           // left bearing from pen position
  int16_t yoff;           // top offset from baseline (negative = above)
  int16_t advance;
};

// One glyph of shaped text (Font::shape): the face's glyph, the byte of the text its cluster
// starts at, and where it goes, in 64ths of a pixel. The pen moves on by `advance`; the glyph is
// drawn `dx` along and `dy` up from where the pen is.
struct ShapedGlyph {
  uint32_t glyph;
  uint32_t cluster;
  int32_t advance;
  int32_t dx;
  int32_t dy;
};

// Scripts whose letters take their shape from their neighbours, joining, reordering and stacking,
// so that a word of them is shaped whole (Font::shape) rather than drawn a codepoint at a time:
// Hebrew's points, Arabic, Syriac, Thaana, N'Ko and the rest of 0600-08FF, the Indic scripts
// (Devanagari to Sinhala), Thai, Lao and Tibetan, Myanmar, Khmer, and Devanagari's extensions.
inline bool needsShaping(uint32_t cp) {
  return (cp >= 0x0591 && cp <= 0x05C7) || (cp >= 0x0600 && cp <= 0x08FF) ||
         (cp >= 0x0900 && cp <= 0x0DFF) || (cp >= 0x0E00 && cp <= 0x0FFF) ||
         (cp >= 0x1000 && cp <= 0x109F) || (cp >= 0x1780 && cp <= 0x17FF) ||
         (cp >= 0xA8E0 && cp <= 0xA8FF);
}

class Font {
 public:
  virtual ~Font() = default;

  // Shapes `text` (UTF-8, all one direction: right to left if `rtl`) as the font's own GSUB and
  // GPOS have it, into at most `max` glyphs in `out`, in the order they are seen, left to right.
  // Returns how many glyphs the text shapes to (more than `max` if they didn't all fit), or -1
  // where the font doesn't shape: its text is drawn a codepoint at a time. A font made of
  // several faces says which drew the glyphs in *face (FontChain::face).
  virtual int32_t shape(const char* text, uint32_t len, uint16_t sizePx, uint8_t styleFlags,
                        bool rtl, ShapedGlyph* out, uint32_t max, uint8_t* face) {
    (void)text;
    (void)len;
    (void)sizePx;
    (void)styleFlags;
    (void)rtl;
    (void)out;
    (void)max;
    (void)face;
    return -1;
  }

  // The same, by the face shape() named in *face: for a piece of a text it shaped whole, such as
  // what a line break leaves of a word, which by itself could be given another face (a dash has no
  // script), whose glyphs aren't numbered as that one's are. A font of one face has no other.
  virtual int32_t shapeBy(uint8_t face, const char* text, uint32_t len, uint16_t sizePx, uint8_t styleFlags,
                          bool rtl, ShapedGlyph* out, uint32_t max) {
    (void)face;
    return shape(text, len, sizePx, styleFlags, rtl, out, max, nullptr);
  }

  // Horizontal advance of one codepoint, in pixels.
  virtual int16_t advance(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags) = 0;

  // Baseline-to-baseline line height for a size, in pixels.
  virtual int16_t lineHeight(uint16_t sizePx) = 0;

  // Distance from line top to baseline, in pixels.
  virtual int16_t ascent(uint16_t sizePx) = 0;

  // Ligature substitution: the single codepoint that replaces the pair
  // (left, right) — e.g. 'f'+'i' → U+FB01 — or 0 when none applies. Pairs
  // chain (U+FB00+'i' → U+FB03). Layout applies this during measurement AND
  // bakes the substituted codepoint into page-run text, so rendering and
  // caching need no ligature logic of their own.
  virtual uint32_t ligature(uint32_t left, uint32_t right, uint8_t styleFlags) {
    (void)left;
    (void)right;
    (void)styleFlags;
    return 0;
  }

  // Kerning adjustment applied between `left` and `right`, in pixels
  // (usually zero or negative). Layout adds this during measurement so line
  // breaks account for it; fonts without kerning data keep the default.
  virtual int16_t kerning(uint32_t left, uint32_t right, uint16_t sizePx, uint8_t styleFlags) {
    (void)left;
    (void)right;
    (void)sizePx;
    (void)styleFlags;
    return 0;
  }

  // The advance and the kerning as the font has them before rounding, in 64ths of a pixel
  // (26.6). Text is placed by these: the pen kept in 64ths and each letter put at the whole
  // pixel nearest it (Pen.h), so the rounding of each letter doesn't add up along a word and
  // leave gaps in it. Layout measures by them too, so a word is as wide as it is drawn. A font
  // with no finer metrics gives its whole pixels; these defaults do that.
  virtual int32_t advance26_6(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags) {
    return static_cast<int32_t>(advance(codepoint, sizePx, styleFlags)) * 64;
  }
  virtual int32_t kerning26_6(uint32_t left, uint32_t right, uint16_t sizePx, uint8_t styleFlags) {
    return static_cast<int32_t>(kerning(left, right, sizePx, styleFlags)) * 64;
  }

  // Whether the font can draw `codepoint` at all. Layout uses this to keep a
  // shaping substitution (Arabic presentation forms) only when the font has
  // the substituted glyph, falling back to the base letter otherwise. The
  // default claims everything so metrics-only fakes stay simple.
  virtual bool covers(uint32_t codepoint) {
    (void)codepoint;
    return true;
  }
};

// A Font that can also rasterize — what PageRenderer and FontChain
// consume. TtfFont implements it over stb_truetype; FreeInkUI's opt-in
// FreeInkUIBookFont.h implements it over the bundled bitmap font so books
// render with no font files at all.
class RasterFont : public Font {
 public:
  virtual bool hasGlyph(uint32_t codepoint) const = 0;
  bool covers(uint32_t codepoint) override { return hasGlyph(codepoint); }
  // Returns nullptr for missing glyphs. The bitmap must stay valid until the
  // next rasterize() call on the same font.
  virtual const GlyphBitmap* rasterize(uint32_t codepoint, uint16_t sizePx) = 0;
  // A glyph by its number in the face, as shape() gives them, as rasterize() gives a codepoint's;
  // nullptr where the face doesn't shape, or the glyph is missing.
  virtual const GlyphBitmap* rasterizeGlyph(uint32_t glyph, uint16_t sizePx) {
    (void)glyph;
    (void)sizePx;
    return nullptr;
  }
};

}  // namespace font
}  // namespace freeink
