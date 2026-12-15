// FreeInkBook — tolerant CSS subset parser and cascade.

#include "css/Css.h"

#include <string.h>

#include "BookFont.h"
#include "epub/PackageParsers.h"

namespace freeink {
namespace book {

namespace {

// A sheet is read this much at a time; a rule longer than this is passed over.
constexpr uint32_t kSheetPiece = 16 * 1024;

uint32_t fnv1a(const char* s, uint32_t len) {
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < len; ++i) {
    hash ^= static_cast<uint8_t>(s[i]);
    hash *= 16777619u;
  }
  return hash;
}

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

struct Cursor {
  const char* p;
  const char* end;

  bool done() const { return p >= end; }
  char peek() const { return p < end ? *p : '\0'; }
  void skipSpaceAndComments() {
    for (;;) {
      while (p < end && isSpace(*p)) ++p;
      if (p + 1 < end && p[0] == '/' && p[1] == '*') {
        p += 2;
        while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) ++p;
        p = p + 2 <= end ? p + 2 : end;
        continue;
      }
      return;
    }
  }
};

// Parses "<number><unit>" into % of em. Returns -1 if unusable.
int32_t lengthToPct(const char* v, uint32_t len, bool* rootRelativeOut = nullptr) {
  if (rootRelativeOut != nullptr) *rootRelativeOut = false;
  // number
  uint32_t i = 0;
  bool neg = false;
  if (i < len && (v[i] == '-' || v[i] == '+')) {
    neg = v[i] == '-';
    ++i;
  }
  int32_t whole = 0;
  int32_t frac = 0;
  int32_t fracDiv = 1;
  bool any = false;
  while (i < len && v[i] >= '0' && v[i] <= '9') {
    whole = whole * 10 + (v[i] - '0');
    ++i;
    any = true;
  }
  if (i < len && v[i] == '.') {
    ++i;
    while (i < len && v[i] >= '0' && v[i] <= '9' && fracDiv < 1000) {
      frac = frac * 10 + (v[i] - '0');
      fracDiv *= 10;
      ++i;
      any = true;
    }
    while (i < len && v[i] >= '0' && v[i] <= '9') ++i;  // digits past 1/1000 are dropped
  }
  if (!any) return -1;
  const char* unit = v + i;
  const uint32_t unitLen = len - i;
  int32_t pct;
  if (unitLen == 0 && whole == 0 && frac == 0) {
    pct = 0;  // bare 0
  } else if (unitLen == 2 && strncmp(unit, "em", 2) == 0) {
    pct = whole * 100 + frac * 100 / fracDiv;
  } else if (unitLen == 3 && strncmp(unit, "rem", 3) == 0) {
    pct = whole * 100 + frac * 100 / fracDiv;
    if (rootRelativeOut != nullptr) *rootRelativeOut = true;
  } else if (unitLen == 1 && unit[0] == '%') {
    pct = whole + (fracDiv > 1 ? frac / fracDiv : 0);
  } else if (unitLen == 2 && strncmp(unit, "px", 2) == 0) {
    pct = (whole * 100 + frac * 100 / fracDiv) / 16;  // 16 px nominal em
  } else if (unitLen == 2 && strncmp(unit, "pt", 2) == 0) {
    pct = (whole * 100 + frac * 100 / fracDiv) / 12;  // 12 pt nominal em
  } else {
    return -1;
  }
  if (neg) pct = 0;  // negative indents/margins degrade to 0
  return pct;
}

bool isGenericFamily(uint32_t hash);

// font-family: the first of its names the book declares a face of, else the
// reader's font (0); `inherit` leaves it unset. Passed over with no table, or
// one with no families, so a book with no fonts of its own is laid out as
// before.
void applyFontFamily(CssDecl* decl, const char* value, uint32_t valueLen, const CssFontTable* fonts) {
  if (fonts == nullptr || fonts->familyCount == 0) return;
  uint32_t i = 0;
  while (i < valueLen) {
    const uint32_t start = i;
    char quote = 0;
    while (i < valueLen && (quote != 0 || value[i] != ',')) {
      if (quote == 0 && (value[i] == '"' || value[i] == '\'')) quote = value[i];
      else if (quote != 0 && value[i] == quote) quote = 0;
      ++i;
    }
    const uint32_t hash = cssFamilyHash(value + start, i - start);
    if (hash == cssFamilyHash("inherit", 7)) return;
    const uint8_t family = fonts->family(hash);
    if (family != 0) {
      decl->family = static_cast<int8_t>(family);
      return;
    }
    if (isGenericFamily(hash)) break;  // what follows a generic name is never reached
    ++i;                               // ','
  }
  decl->family = 0;
}

void applyDeclaration(CssDecl* decl, const char* prop, uint32_t propLen, const char* value,
                      uint32_t valueLen, const CssFontTable* fonts) {
  // Trim value.
  while (valueLen > 0 && isSpace(value[0])) {
    ++value;
    --valueLen;
  }
  while (valueLen > 0 && isSpace(value[valueLen - 1])) --valueLen;
  if (valueLen == 0) return;

  auto propIs = [&](const char* name) {
    return propLen == strlen(name) && strncmp(prop, name, propLen) == 0;
  };
  auto valueIs = [&](const char* name) {
    return valueLen == strlen(name) && strncmp(value, name, valueLen) == 0;
  };

  if (propIs("font-size")) {
    if (valueIs("xx-small")) decl->sizePct = 58;
    else if (valueIs("x-small")) decl->sizePct = 69;
    else if (valueIs("small") || valueIs("smaller")) decl->sizePct = 87;
    else if (valueIs("medium")) decl->sizePct = 100;
    else if (valueIs("large") || valueIs("larger")) decl->sizePct = 120;
    else if (valueIs("x-large")) decl->sizePct = 150;
    else if (valueIs("xx-large")) decl->sizePct = 200;
    else {
      bool rootRelative = false;
      const int32_t pct = lengthToPct(value, valueLen, &rootRelative);
      if (pct > 0) {
        decl->sizePct = static_cast<uint16_t>(pct > 400 ? 400 : pct);
        decl->sizeRootRelative = rootRelative;
      }
    }
  } else if (propIs("font-weight")) {
    if (valueIs("bold") || valueIs("bolder")) decl->weightBold = 1;
    else if (valueIs("normal") || valueIs("lighter")) decl->weightBold = 0;
    else if (value[0] >= '1' && value[0] <= '9') decl->weightBold = value[0] >= '6' ? 1 : 0;
  } else if (propIs("font-style")) {
    if (valueIs("italic") || valueIs("oblique")) decl->styleItalic = 1;
    else if (valueIs("normal")) decl->styleItalic = 0;
  } else if (propIs("text-align")) {
    if (valueIs("left") || valueIs("start")) decl->align = TextAlign::Left;
    else if (valueIs("right") || valueIs("end")) decl->align = TextAlign::Right;
    else if (valueIs("center")) decl->align = TextAlign::Center;
    else if (valueIs("justify")) decl->align = TextAlign::Justify;
  } else if (propIs("text-indent")) {
    const int32_t pct = lengthToPct(value, valueLen);
    if (pct >= 0) decl->textIndentPct = static_cast<int16_t>(pct > 1000 ? 1000 : pct);
  } else if (propIs("margin-left")) {
    const int32_t pct = lengthToPct(value, valueLen);
    if (pct >= 0) decl->marginLeftPct = static_cast<int16_t>(pct > 1000 ? 1000 : pct);
  } else if (propIs("margin-top")) {
    const int32_t pct = lengthToPct(value, valueLen);
    if (pct >= 0) decl->marginTopPct = static_cast<int16_t>(pct > 1000 ? 1000 : pct);
  } else if (propIs("margin-bottom")) {
    const int32_t pct = lengthToPct(value, valueLen);
    if (pct >= 0) decl->marginBottomPct = static_cast<int16_t>(pct > 1000 ? 1000 : pct);
  } else if (propIs("margin")) {
    // Shorthand: top [right [bottom [left]]] — we take top and bottom.
    const char* parts[4] = {nullptr, nullptr, nullptr, nullptr};
    uint32_t partLens[4] = {0, 0, 0, 0};
    uint32_t count = 0;
    uint32_t i = 0;
    while (i < valueLen && count < 4) {
      while (i < valueLen && isSpace(value[i])) ++i;
      const uint32_t start = i;
      while (i < valueLen && !isSpace(value[i])) ++i;
      if (i > start) {
        parts[count] = value + start;
        partLens[count] = i - start;
        ++count;
      }
    }
    if (count > 0) {
      const int32_t top = lengthToPct(parts[0], partLens[0]);
      const uint32_t bottomIdx = count >= 3 ? 2 : 0;
      const int32_t bottom = lengthToPct(parts[bottomIdx], partLens[bottomIdx]);
      const uint32_t leftIdx = count >= 4 ? 3 : (count >= 2 ? 1 : 0);
      const int32_t left = lengthToPct(parts[leftIdx], partLens[leftIdx]);
      if (top >= 0) decl->marginTopPct = static_cast<int16_t>(top > 1000 ? 1000 : top);
      if (bottom >= 0) decl->marginBottomPct = static_cast<int16_t>(bottom > 1000 ? 1000 : bottom);
      if (left >= 0) decl->marginLeftPct = static_cast<int16_t>(left > 1000 ? 1000 : left);
    }
  } else if (propIs("display")) {
    // Any other value shows the element, so a more specific rule can bring back one
    // a broader rule hid. Which of them lay an element out as a block of its own: a
    // <span> or <a> styled so starts a paragraph, as a browser shows it
    if (valueIs("none")) {
      decl->displayNone = 1;
    } else {
      decl->displayNone = 0;
      static const char* const kBlockish[] = {"block", "flex", "grid", "list-item", "table", "flow-root",
                                              "table-row", "table-cell", "table-caption"};
      static const char* const kInline[] = {"inline", "inline-block", "inline-flex", "inline-grid",
                                            "inline-table", "contents"};
      for (const char* v : kBlockish) {
        if (valueIs(v)) decl->displayBlock = 1;
      }
      for (const char* v : kInline) {
        if (valueIs(v)) decl->displayBlock = 0;
      }
    }
  } else if (propIs("text-decoration") || propIs("text-decoration-line")) {
    if (valueIs("underline")) decl->underline = 1;
    else if (valueIs("none")) decl->underline = 0;
  } else if (propIs("vertical-align")) {
    if (valueIs("super")) decl->vertAlign = 1;
    else if (valueIs("sub")) decl->vertAlign = 2;
    else if (valueIs("baseline")) decl->vertAlign = 0;
  } else if (propIs("font-family")) {
    applyFontFamily(decl, value, valueLen, fonts);
  }
}

// Parses the inside of a declaration block into `decl`.
void parseDeclarations(const char* text, uint32_t len, CssDecl* decl, const CssFontTable* fonts) {
  uint32_t i = 0;
  while (i < len) {
    // property
    while (i < len && (isSpace(text[i]) || text[i] == ';')) ++i;
    const uint32_t propStart = i;
    while (i < len && text[i] != ':' && text[i] != ';' && text[i] != '}') ++i;
    if (i >= len || text[i] != ':') {
      while (i < len && text[i] != ';') ++i;
      continue;
    }
    uint32_t propEnd = i;
    while (propEnd > propStart && isSpace(text[propEnd - 1])) --propEnd;
    ++i;  // ':'
    const uint32_t valueStart = i;
    while (i < len && text[i] != ';') ++i;
    applyDeclaration(decl, text + propStart, propEnd - propStart, text + valueStart,
                     i - valueStart, fonts);
  }
}

// Parses one simple selector token ("p", ".note", "p.note", "#ch3", "p.a.b").
// Returns false if it uses anything unsupported (:pseudo, [attr], three
// classes, an id with a class…). `kind` gets kCssStepId or kCssStepTwoClasses
// for a step whose classHash is an id, or two classes summed; else 0.
bool parseSimpleSelector(const char* sel, uint32_t len, uint32_t* elemHash,
                         uint32_t* classHash, uint8_t* kind) {
  *elemHash = 0;
  *classHash = 0;
  *kind = 0;
  if (len == 1 && sel[0] == '*') return true;
  auto stop = [](char c) { return c == '.' || c == '#' || c == ':' || c == '['; };
  uint32_t i = 0;
  while (i < len && !stop(sel[i])) ++i;
  if (i > 0) *elemHash = fnv1a(sel, i);
  if (i < len && sel[i] == '#') {
    const uint32_t idStart = ++i;
    while (i < len && !stop(sel[i])) ++i;
    if (i == idStart) return false;
    *classHash = fnv1a(sel + idStart, i - idStart);
    *kind = kCssStepId;
    return i == len;
  }
  for (uint32_t classes = 0; i < len && sel[i] == '.'; ++classes) {
    if (classes == 2) return false;
    const uint32_t clsStart = ++i;
    while (i < len && !stop(sel[i])) ++i;
    if (i == clsStart) return false;
    *classHash += fnv1a(sel + clsStart, i - clsStart);
    if (classes == 1) *kind = kCssStepTwoClasses;
  }
  return i == len;  // anything left over is unsupported
}

const uint32_t kHashP = fnv1a("p", 1);
const uint32_t kHashHeadings[] = {fnv1a("h1", 2), fnv1a("h2", 2), fnv1a("h3", 2),
                                  fnv1a("h4", 2), fnv1a("h5", 2), fnv1a("h6", 2)};
const uint32_t kHashBody = fnv1a("body", 4);
const uint32_t kHashHtml = fnv1a("html", 4);

// Parses a selector chain ("div.verse > p") into `rule`'s subject and
// ancestors. Returns false for anything we would match wrongly: sibling
// combinators, unsupported simple selectors, or a chain too long to keep.
bool parseSelectorChain(const char* s, const char* end, CssRule* rule) {
  CssSimpleSelector steps[kCssMaxAncestors + 1];
  uint8_t kinds[kCssMaxAncestors + 1];
  uint32_t count = 0;
  const char* p = s;
  for (;;) {
    while (p < end && (isSpace(*p) || *p == '>')) ++p;
    if (p >= end) break;
    if (*p == '+' || *p == '~') return false;
    const char* start = p;
    while (p < end && !isSpace(*p) && *p != '>' && *p != '+' && *p != '~') ++p;
    CssSimpleSelector step;
    uint8_t kind = 0;
    if (!parseSimpleSelector(start, static_cast<uint32_t>(p - start), &step.elemHash,
                             &step.classHash, &kind)) {
      return false;
    }
    const bool any = step.elemHash == 0 && step.classHash == 0;
    if (any && p < end) continue;  // "* p": inside anything is inside the document
    if (count == kCssMaxAncestors + 1) return false;
    kinds[count] = kind;
    steps[count++] = step;
  }
  if (count == 0) return false;
  rule->elemHash = steps[count - 1].elemHash;
  rule->classHash = steps[count - 1].classHash;
  rule->ancestorCount = static_cast<uint8_t>(count - 1);
  rule->stepKinds = kinds[count - 1];
  for (uint32_t i = 0; i < kCssMaxAncestors; ++i) {
    rule->ancestors[i] = i + 1 < count ? steps[count - 2 - i] : CssSimpleSelector{0, 0};
    if (i + 1 < count) rule->stepKinds |= static_cast<uint8_t>(kinds[count - 2 - i] << (i + 1));
  }
  return true;
}

bool hasClass(const uint32_t* hashes, uint32_t count, uint32_t classHash) {
  for (uint32_t c = 0; c < count; ++c) {
    if (hashes[c] == classHash) return true;
  }
  return false;
}

// Whether step `step` of a rule (0 the subject, a + 1 ancestor a) matches `e`,
// as the rule's stepKinds say its classHash is to be read.
bool stepMatches(const CssSimpleSelector& sel, const CssElement& e, uint8_t stepKinds, uint32_t step) {
  if (sel.elemHash != 0 && sel.elemHash != e.elemHash) return false;
  if (sel.classHash == 0) return true;
  if (stepKinds & (kCssStepId << step)) return e.idHash == sel.classHash;
  if (stepKinds & (kCssStepTwoClasses << step)) {
    for (uint32_t a = 0; a < e.classCount; ++a) {
      for (uint32_t b = a + 1; b < e.classCount; ++b) {
        if (e.classHashes[a] + e.classHashes[b] == sel.classHash) return true;
      }
    }
    return false;
  }
  return hasClass(e.classHashes, e.classCount, sel.classHash);
}

// Ids, then classes, then elements, over the whole chain.
uint32_t specificity(const CssRule& rule) {
  uint32_t ids = 0;
  uint32_t classes = 0;
  uint32_t elems = 0;
  for (uint32_t step = 0; step <= rule.ancestorCount; ++step) {
    const CssSimpleSelector& sel =
        step == 0 ? CssSimpleSelector{rule.elemHash, rule.classHash} : rule.ancestors[step - 1];
    if (sel.elemHash != 0) ++elems;
    if (sel.classHash == 0) continue;
    if (rule.stepKinds & (kCssStepId << step)) ++ids;
    else classes += (rule.stepKinds & (kCssStepTwoClasses << step)) ? 2 : 1;
  }
  return ids * 65536 + classes * 256 + elems;
}

const uint32_t kGenericFamilies[] = {
    cssFamilyHash("serif", 5),     cssFamilyHash("sans-serif", 10), cssFamilyHash("monospace", 9),
    cssFamilyHash("cursive", 7),   cssFamilyHash("fantasy", 7),     cssFamilyHash("system-ui", 9),
    cssFamilyHash("ui-serif", 8),  cssFamilyHash("ui-sans-serif", 13), cssFamilyHash("ui-monospace", 12),
};

bool isGenericFamily(uint32_t hash) {
  for (uint32_t g : kGenericFamilies) {
    if (g == hash) return true;
  }
  return false;
}

// Whether a @media rule's query list is for a screen: any one of its queries
// whose type is all or screen (or that names none), or, after `not`, another
// type (not amzn-mobi, not print). A query with features in parentheses is
// not taken, nor print, speech or a Kindle's own type.
bool mediaMatches(const char* q, uint32_t len) {
  uint32_t i = 0;
  if (len == 0) return true;
  while (i < len) {
    const uint32_t start = i;
    bool features = false;
    while (i < len && q[i] != ',') {
      if (q[i] == '(') features = true;
      ++i;
    }
    const uint32_t end = i++;
    if (features) continue;
    // Words of the query, lower-cased as they're compared
    uint32_t w = start;
    bool negate = false;
    auto word = [&](const char* name) {
      while (w < end && isSpace(q[w])) ++w;
      const uint32_t n = static_cast<uint32_t>(strlen(name));
      if (w + n > end) return false;
      for (uint32_t k = 0; k < n; ++k) {
        char c = q[w + k];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        if (c != name[k]) return false;
      }
      if (w + n < end && !isSpace(q[w + n])) return false;
      w += n;
      return true;
    };
    if (word("not")) negate = true;
    else word("only");
    const bool screen = word("all") || word("screen");
    while (w < end && isSpace(q[w])) ++w;
    const bool typeless = w == end && !negate;
    if (typeless || screen != negate) return true;
  }
  return false;
}

}  // namespace

void CssDecl::applyOver(const CssDecl& over) {
  if (over.sizePct != 0) {
    sizePct = over.sizePct;
    sizeRootRelative = over.sizeRootRelative;
  }
  if (over.weightBold >= 0) weightBold = over.weightBold;
  if (over.styleItalic >= 0) styleItalic = over.styleItalic;
  if (over.align != TextAlign::Inherit) align = over.align;
  if (over.textIndentPct >= 0) textIndentPct = over.textIndentPct;
  if (over.marginLeftPct >= 0) marginLeftPct = over.marginLeftPct;
  if (over.marginTopPct >= 0) marginTopPct = over.marginTopPct;
  if (over.marginBottomPct >= 0) marginBottomPct = over.marginBottomPct;
  if (over.displayNone >= 0) displayNone = over.displayNone;
  if (over.displayBlock >= 0) displayBlock = over.displayBlock;
  if (over.underline >= 0) underline = over.underline;
  if (over.vertAlign >= 0) vertAlign = over.vertAlign;
  if (over.family >= 0) family = over.family;
}

uint32_t cssFamilyHash(const char* name, uint32_t len) {
  while (len > 0 && (isSpace(name[0]) || name[0] == '"' || name[0] == '\'')) {
    ++name;
    --len;
  }
  while (len > 0 && (isSpace(name[len - 1]) || name[len - 1] == '"' || name[len - 1] == '\'')) --len;
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < len; ++i) {
    char c = name[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    hash ^= static_cast<uint8_t>(c);
    hash *= 16777619u;
  }
  return hash;
}

uint8_t CssFontTable::family(uint32_t nameHash) const {
  for (uint8_t f = 0; f < familyCount; ++f) {
    if (familyHashes[f] == nameHash) return static_cast<uint8_t>(f + 1);
  }
  return 0;
}

bool CssStylesheetBuilder::begin(Arena& arena, uint16_t maxRules) {
  arena_ = &arena;
  maxRules_ = maxRules < kMaxRules ? maxRules : kMaxRules;
  rules_ = arena.allocArray<CssRule>(maxRules_);
  ruleCount_ = 0;
  skippedSheets_ = 0;
  contentHash_ = 2166136261u;
  return rules_ != nullptr;
}

void CssStylesheetBuilder::setFonts(CssFontTable* table, Arena* keep, bool collect) {
  fonts_ = table;
  keep_ = keep;
  collectFonts_ = collect && table != nullptr && keep != nullptr;
}

void CssStylesheetBuilder::addText(const char* css, uint32_t len, const char* sheetPath) {
  if (rules_ == nullptr) return;  // begin() failed — stay inert
  if (!collectFonts_) {
    for (uint32_t i = 0; i < len; ++i) {
      contentHash_ ^= static_cast<uint8_t>(css[i]);
      contentHash_ *= 16777619u;
    }
  }
  parseRules(css, len, true, sheetPath);
}

// One @font-face: its family, style and the first of its files that is a
// TrueType, OpenType or WOFF font (not WOFF2, SVG or EOT), into the table.
void CssStylesheetBuilder::addFontFace(const char* decls, uint32_t len, const char* sheetPath) {
  uint32_t familyHash = 0;
  uint8_t style = 0;
  const char* src = nullptr;
  uint32_t srcLen = 0;
  uint32_t i = 0;
  while (i < len) {
    while (i < len && (isSpace(decls[i]) || decls[i] == ';')) ++i;
    const uint32_t propStart = i;
    while (i < len && decls[i] != ':' && decls[i] != ';') ++i;
    if (i >= len || decls[i] != ':') continue;
    uint32_t propEnd = i;
    while (propEnd > propStart && isSpace(decls[propEnd - 1])) --propEnd;
    const uint32_t valueStart = ++i;
    char quote = 0;
    while (i < len && (quote != 0 || decls[i] != ';')) {
      if (quote == 0 && (decls[i] == '"' || decls[i] == '\'')) quote = decls[i];
      else if (quote != 0 && decls[i] == quote) quote = 0;
      ++i;
    }
    const char* prop = decls + propStart;
    const uint32_t propLen = propEnd - propStart;
    auto propIs = [&](const char* name) {
      return propLen == strlen(name) && strncmp(prop, name, propLen) == 0;
    };
    if (propIs("font-family")) {
      familyHash = cssFamilyHash(decls + valueStart, i - valueStart);
    } else if (propIs("font-weight") || propIs("font-style")) {
      CssDecl d;
      applyDeclaration(&d, prop, propLen, decls + valueStart, i - valueStart, nullptr);
      if (d.weightBold == 1) style |= StyleBold;
      if (d.styleItalic == 1) style |= StyleItalic;
    } else if (propIs("src") && src == nullptr) {
      // The first url() of a usable format, of a comma-separated list
      uint32_t at = valueStart;
      while (at < i && src == nullptr) {
        uint32_t entryEnd = at;
        char q = 0;
        while (entryEnd < i && (q != 0 || decls[entryEnd] != ',')) {
          if (q == 0 && (decls[entryEnd] == '"' || decls[entryEnd] == '\'')) q = decls[entryEnd];
          else if (q != 0 && decls[entryEnd] == q) q = 0;
          ++entryEnd;
        }
        const char* e = decls + at;
        const uint32_t elen = entryEnd - at;
        const char* url = nullptr;
        for (uint32_t k = 0; k + 4 <= elen; ++k) {
          if (strncmp(e + k, "url(", 4) == 0) {
            url = e + k + 4;
            break;
          }
        }
        if (url != nullptr) {
          const char* urlEnd = static_cast<const char*>(memchr(url, ')', static_cast<size_t>(e + elen - url)));
          if (urlEnd != nullptr) {
            const char* u = url;
            while (u < urlEnd && (isSpace(*u) || *u == '"' || *u == '\'')) ++u;
            const char* ue = urlEnd;
            while (ue > u && (isSpace(ue[-1]) || ue[-1] == '"' || ue[-1] == '\'')) --ue;
            auto has = [&](const char* text, const char* from, const char* to) {
              const uint32_t n = static_cast<uint32_t>(strlen(text));
              for (const char* c = from; c + n <= to; ++c) {
                bool same = true;
                for (uint32_t k = 0; k < n && same; ++k) {
                  char ch = c[k];
                  if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + 32);
                  same = ch == text[k];
                }
                if (same) return true;
              }
              return false;
            };
            const bool unusable = has(".woff2", u, ue) || has(".svg", u, ue) || has(".eot", u, ue) ||
                                  has("woff2", urlEnd, e + elen) || has("svg", urlEnd, e + elen) ||
                                  has("embedded-opentype", urlEnd, e + elen);
            if (!unusable && ue > u) {
              src = u;
              srcLen = static_cast<uint32_t>(ue - u);
            }
          }
        }
        at = entryEnd + 1;
      }
    }
  }
  if (familyHash == 0 || src == nullptr || isGenericFamily(familyHash)) return;
  uint8_t family = fonts_->family(familyHash);
  if (family == 0) {
    if (fonts_->familyCount == kCssMaxFamilies) return;
    fonts_->familyHashes[fonts_->familyCount++] = familyHash;
    family = fonts_->familyCount;
  }
  if (fonts_->faceCount == kCssMaxFaces) return;
  for (uint8_t f = 0; f < fonts_->faceCount; ++f) {
    if (fonts_->faces[f].family == family && fonts_->faces[f].styleFlags == style) return;  // the first wins
  }
  char dir[256];
  char href[256];
  if (srcLen >= sizeof(href) || !dirName(sheetPath != nullptr ? sheetPath : "", dir, sizeof(dir))) return;
  memcpy(href, src, srcLen);
  href[srcLen] = '\0';
  const char* resolved = resolveHref(*keep_, dir, href, nullptr);
  if (resolved == nullptr) return;
  fonts_->faces[fonts_->faceCount++] = {family, style, resolved};
}

uint32_t CssStylesheetBuilder::parseRules(const char* css, uint32_t len, bool last, const char* sheetPath) {
  Cursor cur{css, css + len};
  const char* end = css + len;
  for (;;) {
    // Space and whole comments; a comment the piece ends in is kept for the
    // next piece, which ends it
    for (;;) {
      while (!cur.done() && isSpace(cur.peek())) ++cur.p;
      if (!(cur.p + 1 < end && cur.p[0] == '/' && cur.p[1] == '*')) break;
      const char* close = cur.p + 2;
      while (close + 1 < end && !(close[0] == '*' && close[1] == '/')) ++close;
      if (close + 1 >= end) {
        if (!last) return static_cast<uint32_t>(cur.p - css);
        cur.p = end;
        break;
      }
      cur.p = close + 2;
    }
    if (cur.done()) return len;
    const char* ruleStart = cur.p;

    if (cur.peek() == '@') {
      // Its name, then its prelude up to the block or the ';' that ends it
      const char* name = ++cur.p;
      while (!cur.done() && !isSpace(cur.peek()) && cur.peek() != '{' && cur.peek() != ';') ++cur.p;
      const uint32_t nameLen = static_cast<uint32_t>(cur.p - name);
      const char* prelude = cur.p;
      while (!cur.done() && cur.peek() != '{' && cur.peek() != ';') ++cur.p;
      if (cur.done()) return last ? len : static_cast<uint32_t>(ruleStart - css);
      if (cur.peek() == ';') {  // @charset, @import, @namespace
        ++cur.p;
        continue;
      }
      const char* preludeEnd = cur.p;
      const char* inner = ++cur.p;
      int depth = 1;
      while (!cur.done() && depth > 0) {
        const char c = *cur.p++;
        if (c == '{') ++depth;
        else if (c == '}') --depth;
      }
      if (depth > 0 && !last) return static_cast<uint32_t>(ruleStart - css);
      const char* innerEnd = depth > 0 ? end : cur.p - 1;
      const uint32_t innerLen = static_cast<uint32_t>(innerEnd - inner);
      if (nameLen == 5 && strncmp(name, "media", 5) == 0) {
        if (mediaMatches(prelude, static_cast<uint32_t>(preludeEnd - prelude))) {
          parseRules(inner, innerLen, true, sheetPath);
        }
      } else if (nameLen == 9 && strncmp(name, "font-face", 9) == 0 && collectFonts_) {
        addFontFace(inner, innerLen, sheetPath);
      }
      continue;
    }

    // Selector list up to '{', then the declarations up to '}'
    while (!cur.done() && cur.peek() != '{') ++cur.p;
    if (cur.done()) return last ? len : static_cast<uint32_t>(ruleStart - css);
    const char* selStart = ruleStart;
    const char* selEnd = cur.p;
    ++cur.p;  // '{'
    const char* declStart = cur.p;
    while (!cur.done() && cur.peek() != '}') ++cur.p;
    if (cur.done() && !last) return static_cast<uint32_t>(ruleStart - css);
    const char* declEnd = cur.p;
    if (!cur.done()) ++cur.p;  // '}'
    if (collectFonts_) continue;  // only @font-face, this time through

    CssDecl decl;
    parseDeclarations(declStart, static_cast<uint32_t>(declEnd - declStart), &decl, fonts_);

    // One rule per selector in the comma list, each a chain of simple
    // selectors; a chain we can't match exactly is dropped.
    const char* s = selStart;
    while (s < selEnd) {
      const char* comma = static_cast<const char*>(memchr(s, ',', selEnd - s));
      const char* stop = comma != nullptr ? comma : selEnd;
      CssRule rule;
      if (ruleCount_ < maxRules_ && parseSelectorChain(s, stop, &rule)) {
        rule.decl = decl;
        const bool bare = rule.classHash == 0 && rule.ancestorCount == 0;
        const bool bodyText = bare && (rule.elemHash == kHashP || rule.elemHash == kHashBody ||
                                       rule.elemHash == kHashHtml);
        if (bodyText && rule.decl.family > 0 && keep_ != nullptr) {
          fonts_->bodyFamilies |= static_cast<uint8_t>(1u << (rule.decl.family - 1));
        }
        if (rule.decl.family >= 0) {
          bool heading = false;
          for (uint32_t h : kHashHeadings) heading = heading || rule.elemHash == h;
          if (!heading && familyRules_[rule.decl.family] < 0xFFFF) ++familyRules_[rule.decl.family];
        }
        if (readerOwnsBody_) {
          if (rule.decl.align == TextAlign::Justify) {
            rule.decl.align = TextAlign::Reader;
          } else if (bare && rule.decl.align == TextAlign::Left) {
            rule.decl.align = TextAlign::ReaderLeft;
          }
          if (bodyText && rule.decl.sizePct != 0) {
            rule.decl.sizePct = 0;
            rule.decl.sizeRootRelative = false;
          }
        }
        rules_[ruleCount_++] = rule;
      }
      s = comma != nullptr ? comma + 1 : selEnd;
    }
  }
}

BookStatus CssStylesheetBuilder::addSheet(BookSource& source, const ZipEntry& entry,
                                          Arena& scratch) {
  if (rules_ == nullptr) return BookStatus::Ok;
  const size_t marked = scratch.mark();
  ZipEntryReader reader;
  BookStatus status = reader.open(source, entry, scratch);
  if (status != BookStatus::Ok) {
    scratch.release(marked);
    return status;
  }
  char* buf = static_cast<char*>(scratch.alloc(kSheetPiece, 1));
  if (buf == nullptr) {
    scratch.release(marked);
    return BookStatus::OutOfMemory;
  }
  // A piece at a time: the rules wholly in what is read are parsed, and what
  // is left of the last goes to the front, for the next piece to finish
  uint32_t have = 0;
  uint32_t total = 0;
  bool last = false;
  while (!last) {
    const int32_t n = reader.read(buf + have, kSheetPiece - have);
    if (n < 0) {
      scratch.release(marked);
      return BookStatus::IoError;
    }
    have += static_cast<uint32_t>(n);
    total += static_cast<uint32_t>(n);
    last = n == 0 || total >= entry.uncompressedSize;
    uint32_t used = parseRules(buf, have, last, entry.name);
    if (used == 0 && have == kSheetPiece) used = have;  // one rule longer than a piece: passed over
    if (!collectFonts_) {
      for (uint32_t i = 0; i < used; ++i) {
        contentHash_ ^= static_cast<uint8_t>(buf[i]);
        contentHash_ *= 16777619u;
      }
    }
    memmove(buf, buf + used, have - used);
    have -= used;
  }
  scratch.release(marked);
  return BookStatus::Ok;
}

CssStylesheet CssStylesheetBuilder::finish() {
  // No rule names the body's family outright: the one most rules name, if it
  // has four at least and more than every other name together
  if (fonts_ != nullptr && keep_ != nullptr && !collectFonts_ && fonts_->bodyFamilies == 0) {
    uint8_t best = 0;
    uint32_t all = 0;
    for (uint8_t f = 0; f <= kCssMaxFamilies; ++f) {
      all += familyRules_[f];
      if (f > 0 && familyRules_[f] > familyRules_[best]) best = f;
    }
    if (best > 0 && familyRules_[best] >= 4 && familyRules_[best] * 2 > all) {
      fonts_->bodyFamilies = static_cast<uint8_t>(1u << (best - 1));
    }
  }
  CssStylesheet sheet;
  sheet.rules = rules_;
  sheet.ruleCount = ruleCount_;
  sheet.contentHash = contentHash_;
  return sheet;
}

CssDecl parseInlineStyle(const char* text, const CssFontTable* fonts) {
  CssDecl decl;
  if (text != nullptr) parseDeclarations(text, static_cast<uint32_t>(strlen(text)), &decl, fonts);
  return decl;
}

void cssElementFor(CssElement* out, const char* elementLocalName, const char* classAttr,
                   const char* idAttr) {
  out->elemHash = elementLocalName != nullptr
                      ? fnv1a(elementLocalName, static_cast<uint32_t>(strlen(elementLocalName)))
                      : 0;
  out->idHash = idAttr != nullptr && idAttr[0] != '\0' ? fnv1a(idAttr, static_cast<uint32_t>(strlen(idAttr))) : 0;
  out->classCount = 0;
  if (classAttr == nullptr) return;
  const char* p = classAttr;
  while (*p != '\0' && out->classCount < kCssMaxClasses) {
    while (*p != '\0' && isSpace(*p)) ++p;
    const char* start = p;
    while (*p != '\0' && !isSpace(*p)) ++p;
    if (p > start) {
      out->classHashes[out->classCount++] = fnv1a(start, static_cast<uint32_t>(p - start));
    }
  }
}

CssDecl cascadeFor(const CssStylesheet& sheet, const char* elementLocalName,
                   const char* classAttr, const CssDecl* inlineDecl,
                   const CssElement* ancestors, uint32_t ancestorCount, const char* idAttr) {
  CssElement self;
  cssElementFor(&self, elementLocalName, classAttr, idAttr);

  auto ruleMatches = [&](const CssRule& rule) {
    if (rule.elemHash == 0 && rule.classHash == 0 && rule.ancestorCount == 0) {
      return false;  // reject the empty selector
    }
    if (!stepMatches(CssSimpleSelector{rule.elemHash, rule.classHash}, self, rule.stepKinds, 0)) return false;
    // Each ancestor step, nearest first, must match an open element further
    // out than the one before it matched.
    uint32_t next = ancestorCount;
    for (uint32_t a = 0; a < rule.ancestorCount; ++a) {
      bool found = false;
      while (next > 0) {
        --next;
        if (stepMatches(rule.ancestors[a], ancestors[next], rule.stepKinds, a + 1)) {
          found = true;
          break;
        }
      }
      if (!found) return false;
    }
    return true;
  };

  // The matching rules, applied in specificity then document order.
  constexpr uint32_t kMaxMatches = 64;
  uint16_t matched[kMaxMatches];
  uint32_t specs[kMaxMatches];
  uint32_t matchCount = 0;
  for (uint16_t r = 0; r < sheet.ruleCount && matchCount < kMaxMatches; ++r) {
    const CssRule& rule = sheet.rules[r];
    if (!ruleMatches(rule)) continue;
    const uint32_t spec = specificity(rule);
    uint32_t at = matchCount++;
    while (at > 0 && specs[at - 1] > spec) {  // stable insertion
      matched[at] = matched[at - 1];
      specs[at] = specs[at - 1];
      --at;
    }
    matched[at] = r;
    specs[at] = spec;
  }
  CssDecl out;
  for (uint32_t m = 0; m < matchCount; ++m) out.applyOver(sheet.rules[matched[m]].decl);
  if (inlineDecl != nullptr) out.applyOver(*inlineDecl);
  return out;
}

}  // namespace book
}  // namespace freeink
