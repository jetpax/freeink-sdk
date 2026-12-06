/* FreeInkFont's changes to HarfBuzz's HB_TINY configuration (hb_tiny.cc), read by hb-config.hh. */

/* Variable fonts keep their variations: the books' and the interface's fonts are mostly variable,
 * and their bold's marks and kerning are its own (GPOS and GDEF variations), not the regular's.
 * About 50 KB of code. */
#undef HB_NO_VAR
