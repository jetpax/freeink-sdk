#pragma once

// FreeInk SDK — right-to-left text among left-to-right (FreeInkFont).
//
// The bidi the book's layout and a host's lines of text share: a subset of UAX #9 that covers
// what real books and titles hold. A paragraph's direction is its first strong letter's; Hebrew
// and Arabic letters are right to left (level 1), and in a right-to-left paragraph Latin words
// and numbers are embedded left to right (level 2); a neutral between two of a level takes it,
// else the paragraph's. Brackets and guillemets are mirrored in right-to-left runs.

#include <stdint.h>

#include "DrawText.h"

namespace freeink {
namespace font {

enum : uint8_t { kBidiL = 0, kBidiR = 1, kBidiEN = 2, kBidiNeutral = 3 };

inline uint8_t bidiClass(uint32_t cp) {
  if ((cp >= 0x0590 && cp <= 0x05FF) || (cp >= 0xFB1D && cp <= 0xFB4F)) return kBidiR;  // Hebrew
  // Arabic-Indic and Farsi (extended Arabic-Indic) digits, and the Arabic decimal and thousands
  // separators: numbers, read left to right in right-to-left text as European digits are
  if ((cp >= 0x0660 && cp <= 0x066C) || (cp >= 0x06F0 && cp <= 0x06F9)) return kBidiEN;
  if ((cp >= 0x0600 && cp <= 0x07BF) || (cp >= 0x08A0 && cp <= 0x08FF) ||
      (cp >= 0xFB50 && cp <= 0xFDFF) || (cp >= 0xFE70 && cp <= 0xFEFF)) {
    return kBidiR;  // Arabic, Syriac, Thaana and their presentation forms
  }
  if (cp >= '0' && cp <= '9') return kBidiEN;
  if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || (cp >= 0x00C0 && cp <= 0x024F) ||
      (cp >= 0x0370 && cp <= 0x058F) || (cp >= 0x0900 && cp <= 0x1FFF) || cp >= 0x2E80) {
    return kBidiL;  // Latin/Greek/Cyrillic, the Indic and Southeast Asian scripts, CJK
  }
  return kBidiNeutral;
}

// Fills levels[byte] for every byte of text (continuation bytes copy their lead). Returns true
// when the paragraph's direction is right to left (its first strong letter is R). Levels: the
// paragraph's 0 or 1; letters of the other direction, and numbers in a right-to-left paragraph,
// one more.
inline bool bidiLevels(const char* text, uint32_t len, uint8_t* levels) {
  bool baseRtl = false;
  {
    uint32_t i = 0;
    while (i < len) {
      const uint8_t cls = bidiClass(nextCodepoint(text, len, i));
      if (cls == kBidiR) {
        baseRtl = true;
        break;
      }
      if (cls == kBidiL) break;
    }
  }
  const uint8_t base = baseRtl ? 1 : 0;
  // Strong letters and numbers first, neutrals marked 0xFF
  uint32_t i = 0;
  while (i < len) {
    const uint32_t start = i;
    const uint8_t cls = bidiClass(nextCodepoint(text, len, i));
    uint8_t level;
    if (cls == kBidiR) level = 1;                        // R is always odd
    else if (cls == kBidiL) level = base == 0 ? 0 : 2;   // L inside RTL embeds
    else if (cls == kBidiEN) level = base == 0 ? 0 : 2;  // numbers read LTR
    else level = 0xFF;
    for (uint32_t b = start; b < i; ++b) levels[b] = level;
  }
  // Neutrals take the level about them when both sides agree, else the paragraph's (N1/N2,
  // simplified)
  uint32_t pos = 0;
  uint8_t prev = base;
  while (pos < len) {
    if (levels[pos] != 0xFF) {
      prev = levels[pos];
      ++pos;
      continue;
    }
    uint32_t end = pos;
    while (end < len && levels[end] == 0xFF) ++end;
    const uint8_t next = end < len ? levels[end] : base;
    const uint8_t fill = prev == next ? prev : base;
    for (uint32_t b = pos; b < end; ++b) levels[b] = fill;
    pos = end;
  }
  return baseRtl;
}

// UAX #9 L4: a mirrored character's other half, in a right-to-left run.
inline uint32_t bidiMirror(uint32_t cp) {
  switch (cp) {
    case '(': return ')';
    case ')': return '(';
    case '[': return ']';
    case ']': return '[';
    case '{': return '}';
    case '}': return '{';
    case '<': return '>';
    case '>': return '<';
    case 0x00AB: return 0x00BB;  // « »
    case 0x00BB: return 0x00AB;
    default: return cp;
  }
}

}  // namespace font
}  // namespace freeink
