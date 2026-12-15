#pragma once

// FreeInk SDK — CSS subset for FreeInkBook (Phase 4).
//
// Implements the slice of CSS that reflowable books actually use, resolved
// per element during the streaming parse — there is no style tree. The
// tokenizer is tolerant by design: unknown properties, selectors, at-rules,
// and units are skipped, never fatal.
//
// Supported selectors: element, .class, #id, element.class, element#id, two
// classes on one step (p.first.noindent), and descendant or child chains of
// those ("div.verse p", ".note > p", "#chapter-3 p"), up to kCssMaxAncestors
// steps above the element. A child combinator matches as a descendant one. A
// selector using anything else (:pseudo, [attr], sibling combinators, three
// classes on one step, an id and a class on one step) is dropped whole, so it
// never styles elements it was not written for. Rules apply in specificity
// order (ids, then classes, then elements, counted over the whole chain), then
// document order; inline style comes last.
//
// At-rules: @media blocks apply when their query is for the screen (all,
// screen, not amzn-mobi…; a query with features in parentheses, print, speech
// or a Kindle's own type does not); @font-face is read into the book's font
// table (CssFontTable); the rest are skipped. A sheet of any size is read, a
// piece at a time.
//
// Supported properties: font-size (em/%/px/pt/rem + keywords), font-weight,
// font-style, font-family (a book's own @font-face families, else the
// reader's font), text-align, text-indent (em/px), margin-left/margin-top/
// margin-bottom (em/px, also via the margin shorthand), display:none.

#include <stdint.h>

#include "BookArena.h"
#include "BookStorage.h"
#include "BookTypes.h"
#include "epub/ZipCatalog.h"

namespace freeink {
namespace book {

// Reader and ReaderLeft: body text the book sets justified, or left: the
// reader's chosen alignment (LayoutParams::defaultAlign), or the book's own
// where the reader asks for that (LayoutParams::bookAlign); see
// CssStylesheetBuilder::setReaderOwnsBody.
enum class TextAlign : uint8_t { Inherit = 0, Left, Right, Center, Justify, Reader, ReaderLeft };

// A book's own fonts, as its @font-face rules declare them. Families are
// numbered from 1 in the order they are first declared, at most
// kCssMaxFamilies of them; 0 is the reader's font. Text carries its family in
// its style flags (font::StyleFamilyShift), so a page run's family is kept
// wherever its style is.
constexpr uint8_t kCssMaxFamilies = 7;
constexpr uint8_t kCssMaxFaces = 16;

struct CssFontFace {
  uint8_t family;      // 1..kCssMaxFamilies
  uint8_t styleFlags;  // StyleBold and StyleItalic, as its font-weight and font-style say
  const char* href;    // the font file's path in the container
};

struct CssFontTable {
  uint32_t familyHashes[kCssMaxFamilies] = {};  // family i+1's name, hashed (cssFamilyHash)
  uint8_t familyCount = 0;
  CssFontFace faces[kCssMaxFaces] = {};
  uint8_t faceCount = 0;
  // Families the book sets its body text in: bit (family - 1) for each named
  // on a bare html, body or p rule; where none is, the family most of its
  // rules name, if it is well ahead of every other name (as books made in
  // InDesign set paragraphs in classes: .indent, .noindent…). Layout adds the
  // one the <body> element gets from any rule (body.x, .x on it).
  uint8_t bodyFamilies = 0;

  // The family a name is, or 0 if the book declares no face of it.
  uint8_t family(uint32_t nameHash) const;
};

// A family name as font-family and @font-face give it, hashed: quotes and
// surrounding space taken off, ASCII letters folded to lower case.
uint32_t cssFamilyHash(const char* name, uint32_t len);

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
  int8_t family = -1;          // -1 unset, 0 the reader's font, 1.. a book family (CssFontTable)

  // Applies every property `over` declares on top of this one.
  void applyOver(const CssDecl& over);
};

constexpr uint8_t kCssMaxAncestors = 3;
constexpr uint8_t kCssMaxClasses = 4;  // class tokens matched per element

// One step of a selector: an element, a class, or both. Where the rule's
// stepKinds say so, classHash is instead the step's id, or the sum of its two
// classes' hashes.
struct CssSimpleSelector {
  uint32_t elemHash;   // 0 = any element
  uint32_t classHash;  // 0 = no class requirement
};

// CssRule::stepKinds: for the subject (step 0) and each ancestor (step a + 1),
// bit `step` if its classHash is an id, bit `step + 4` if it is two classes.
constexpr uint8_t kCssStepId = 0x01;
constexpr uint8_t kCssStepTwoClasses = 0x10;

struct CssRule {
  uint32_t elemHash;   // 0 = any element
  uint32_t classHash;  // 0 = no class requirement
  // Steps the element must be inside, nearest first ("div.a p" has div.a).
  CssSimpleSelector ancestors[kCssMaxAncestors];
  uint8_t ancestorCount;
  uint8_t stepKinds;
  CssDecl decl;
};

// An open element, as descendant selectors see it.
struct CssElement {
  uint32_t elemHash;
  uint32_t idHash;  // 0 = no id
  uint32_t classHashes[kCssMaxClasses];
  uint8_t classCount;
};

// Fills `out` from an element's local name and raw class and id attributes.
void cssElementFor(CssElement* out, const char* elementLocalName, const char* classAttr,
                   const char* idAttr = nullptr);

struct CssStylesheet {
  const CssRule* rules = nullptr;
  uint16_t ruleCount = 0;
  uint32_t contentHash = 0;  // folds into the layout generation hash
  const CssFontTable* fonts = nullptr;  // the book's own fonts, if it declares any
};

// Accumulates rules from one or more CSS files into a single stylesheet.
// Rules and the builder's working copy live in `arena`.
class CssStylesheetBuilder {
 public:
  static constexpr uint16_t kMaxRules = 512;

  // Holds at most `maxRules` rules (kMaxRules, 512, at most), from `arena`.
  bool begin(Arena& arena, uint16_t maxRules = kMaxRules);

  // Parses one CSS entry from the container, a piece at a time, so a sheet
  // of any size is read in a fixed amount of scratch. Scratch is released on
  // return.
  BookStatus addSheet(BookSource& source, const ZipEntry& entry, Arena& scratch);

  // Parses raw CSS text (for tests or <style> blocks). `sheetPath` is the
  // container path @font-face urls are relative to (nullptr: the root).
  void addText(const char* css, uint32_t len, const char* sheetPath = nullptr);

  // A book's own fonts. With `collect`, @font-face rules are read into
  // `table`, their files' paths kept in `keep`, and nothing else is: a host
  // passes every sheet once so, then again without, for font-family to find
  // the families wherever in the sheets they were declared. Without, the
  // table is only read (a chapter's <style> blocks name the book's families).
  void setFonts(CssFontTable* table, Arena* keep, bool collect);

  CssStylesheet finish();

  // The reader owns the body text's alignment and size. A book's justify,
  // and its left alignment on bare element rules (p, body), mean body text:
  // they become TextAlign::Reader, the reader's chosen alignment. Its font
  // size on bare p, body and html rules is dropped. Left alignment a class or
  // a chain asks for (".verse p", "pre.code"), centre and right still apply.
  void setReaderOwnsBody(bool owns) { readerOwnsBody_ = owns; }

  uint16_t skippedSheets() const { return skippedSheets_; }

 private:
  // Parses the rules wholly in `css`, and returns how many bytes they take:
  // all of it when `last`, else up to the end of the last whole rule, the
  // rest to be parsed with more of the sheet after it.
  uint32_t parseRules(const char* css, uint32_t len, bool last, const char* sheetPath);
  void addFontFace(const char* decls, uint32_t len, const char* sheetPath);

  Arena* arena_ = nullptr;
  uint16_t maxRules_ = 0;
  CssRule* rules_ = nullptr;
  uint16_t ruleCount_ = 0;
  uint16_t skippedSheets_ = 0;
  uint32_t contentHash_ = 2166136261u;
  bool readerOwnsBody_ = false;
  CssFontTable* fonts_ = nullptr;
  Arena* keep_ = nullptr;
  bool collectFonts_ = false;
  // How many rules (headings' aside) name each family, 0 being any name not the book's
  uint16_t familyRules_[kCssMaxFamilies + 1] = {};
};

// Parses an inline style="" attribute value; font-family finds the book's
// families in `fonts` (nullptr: font-family is passed over).
CssDecl parseInlineStyle(const char* text, const CssFontTable* fonts = nullptr);

// Resolves the cascade for one element: rules matching (element, any of the
// element's classes, its id, and the ancestors a chain names) are applied in
// specificity then document order, then `inline` last. `classAttr` and
// `idAttr` are the raw attributes (may be nullptr). `ancestors` are the open
// elements around it, outermost first, `ancestorCount` of them; with none, a
// rule that names ancestors never matches.
CssDecl cascadeFor(const CssStylesheet& sheet, const char* elementLocalName,
                   const char* classAttr, const CssDecl* inlineDecl,
                   const CssElement* ancestors = nullptr, uint32_t ancestorCount = 0,
                   const char* idAttr = nullptr);

}  // namespace book
}  // namespace freeink
