/* FreeInkFont build wrapper: the vendored HarfBuzz (third_party/harfbuzz), built HB_TINY: the
 * OpenType shapers for every script (Indic, Arabic, USE and the rest) and nothing beyond shaping
 * (no AAT, no subsetting, no drawing), with variable fonts' variations kept (hb_config.h). Its memory comes from FontAlloc, so on a board it is
 * PSRAM's, as FreeType's is. Single-threaded (HB_NO_MT): one task lays out and draws text. */
#ifndef HB_TINY
#define HB_TINY
#endif
/* What FreeInkFont changes of HB_TINY: hb_config.h, found from hb-config.hh's own directory */
#define HB_CONFIG_OVERRIDE_H "../../../src/harfbuzz/hb_config.h"
#define HB_CUSTOM_MALLOC
#include "../../third_party/harfbuzz/src/harfbuzz.cc"

#include <string.h>

#include "FontAlloc.h"

extern "C" void* hb_malloc_impl(size_t size) { return fiFontMalloc(size); }

extern "C" void* hb_calloc_impl(size_t nmemb, size_t size) {
  if (size != 0 && nmemb > SIZE_MAX / size) return nullptr;
  void* p = fiFontMalloc(nmemb * size);
  if (p != nullptr) memset(p, 0, nmemb * size);
  return p;
}

extern "C" void* hb_realloc_impl(void* ptr, size_t size) { return fiFontRealloc(ptr, size); }

extern "C" void hb_free_impl(void* ptr) { fiFontFree(ptr); }
