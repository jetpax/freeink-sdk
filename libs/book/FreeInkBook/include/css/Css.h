#pragma once

// FreeInk SDK — CSS subset for FreeInkBook (Phase 4).
//
// Implements the slice of CSS that reflowable books actually use, resolved
// per element during the streaming parse — there is no style tree. The
// tokenizer is tolerant by design: unknown properties, selectors, at-rules,
// and units are skipped, never fatal.
//
// Supported selectors: element, .class, element.class, and descendant or
// child chains of those ("div.verse p", ".note > p"), up to
// kCssMaxAncestors steps above the element. A child combinator matches as a
// descendant one. A selector using anything else (#id, :pseudo, [attr],
// sibling combinators, several classes on one step) is dropped whole, so it
// never styles elements it was not written for. Rules apply in specificity
// order (classes, then elements, counted over the whole chain), then
// document order; inline style comes last.
//
// Supported properties: font-size (em/%/px/pt/rem + keywords), font-weight,
// font-style, text-align, text-indent (em/px), margin-left/margin-top/
// margin-bottom (em/px, also via the margin shorthand), display:none.

#include <stdint.h>

#include "BookArena.h"
#include "BookStorage.h"
#include "BookTypes.h"
#include "epub/ZipCatalog.h"

namespace freeink {
namespace book {

// Reader: the body text's alignment, as the reader chose it (LayoutParams::
// defaultAlign); see CssStylesheetBuilder::setReaderOwnsBody.
enum class TextAlign : uint8_t { Inherit = 0, Left, Right, Center, Justify, Reader };

// One declaration block with per-property "set" sentinels so later rules
// override only what they declare.
struct CssDecl {
  uint16_t sizePct = 0;        // 0 = unset; % of the parent font size
  bool sizeRootRelative = false;  // true = % of reader root size, for rem
  int8_t weightBold = -1;      // -1 unset, 0 normal, 1 bold
  int8_t styleItalic = -1;     // -1 unset, 0 normal, 1 italic
  TextAlign align = TextAlign::Inherit;
  int16_t textIndentPct = -1;  // -1 unset; % of em
  int16_t marginLeftPct = -1;   // -1 unset; % of em, applied as inline/block start margin
  int16_t marginTopPct = -1;   // -1 unset; % of em
  int16_t marginBottomPct = -1;
  int8_t displayNone = -1;     // -1 unset, 1 = display:none, 0 = shown (any other display)
  int8_t displayBlock = -1;    // -1 unset, 1 = starts a block of its own (block, flex, list-item…),
                               // 0 = flows inline (inline, inline-block…)
  int8_t underline = -1;       // -1 unset, 0 none, 1 underline
  int8_t vertAlign = -1;       // -1 unset, 0 baseline, 1 super, 2 sub

  // Applies every property `over` declares on top of this one.
  void applyOver(const CssDecl& over);
};

constexpr uint8_t kCssMaxAncestors = 3;
constexpr uint8_t kCssMaxClasses = 4;  // class tokens matched per element

// One step of a selector: an element, a class, or both.
struct CssSimpleSelector {
  uint32_t elemHash;   // 0 = any element
  uint32_t classHash;  // 0 = no class requirement
};

struct CssRule {
  uint32_t elemHash;   // 0 = any element
  uint32_t classHash;  // 0 = no class requirement
  // Steps the element must be inside, nearest first ("div.a p" has div.a).
  CssSimpleSelector ancestors[kCssMaxAncestors];
  uint8_t ancestorCount;
  CssDecl decl;
};

// An open element, as descendant selectors see it.
struct CssElement {
  uint32_t elemHash;
  uint32_t classHashes[kCssMaxClasses];
  uint8_t classCount;
};

// Fills `out` from an element's local name and raw class attribute.
void cssElementFor(CssElement* out, const char* elementLocalName, const char* classAttr);

struct CssStylesheet {
  const CssRule* rules = nullptr;
  uint16_t ruleCount = 0;
  uint32_t contentHash = 0;  // folds into the layout generation hash
};

// Accumulates rules from one or more CSS files into a single stylesheet.
// Rules and the builder's working copy live in `arena`.
class CssStylesheetBuilder {
 public:
  static constexpr uint16_t kMaxRules = 512;

  // Holds at most `maxRules` rules (kMaxRules, 512, at most), from `arena`.
  bool begin(Arena& arena, uint16_t maxRules = kMaxRules);

  // Parses one CSS entry from the container. Sheets larger than the internal
  // read cap are skipped (counted, not fatal). Scratch is released on return.
  BookStatus addSheet(BookSource& source, const ZipEntry& entry, Arena& scratch);

  // Parses raw CSS text (for tests or <style> blocks).
  void addText(const char* css, uint32_t len);

  CssStylesheet finish();

  // The reader owns the body text's alignment and size. A book's justify,
  // and its left alignment on bare element rules (p, body), mean body text:
  // they become TextAlign::Reader, the reader's chosen alignment. Its font
  // size on bare p, body and html rules is dropped. Left alignment a class or
  // a chain asks for (".verse p", "pre.code"), centre and right still apply.
  void setReaderOwnsBody(bool owns) { readerOwnsBody_ = owns; }

  uint16_t skippedSheets() const { return skippedSheets_; }

 private:
  Arena* arena_ = nullptr;
  uint16_t maxRules_ = 0;
  CssRule* rules_ = nullptr;
  uint16_t ruleCount_ = 0;
  uint16_t skippedSheets_ = 0;
  uint32_t contentHash_ = 2166136261u;
  bool readerOwnsBody_ = false;
};

// Parses an inline style="" attribute value.
CssDecl parseInlineStyle(const char* text);

// Resolves the cascade for one element: rules matching (element, any of the
// element's classes, and the ancestors a chain names) are applied in
// specificity then document order, then `inline` last. `classAttr` is the
// raw class attribute (may be nullptr). `ancestors` are the open elements
// around it, outermost first, `ancestorCount` of them; with none, a rule that
// names ancestors never matches.
CssDecl cascadeFor(const CssStylesheet& sheet, const char* elementLocalName,
                   const char* classAttr, const CssDecl* inlineDecl,
                   const CssElement* ancestors = nullptr, uint32_t ancestorCount = 0);

}  // namespace book
}  // namespace freeink
