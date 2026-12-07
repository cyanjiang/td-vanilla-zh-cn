// Runtime rebaker for Westwood KeyFrame SHP buttons.
//
// The 640x400 sidebar command buttons (Repair/Sell/Map) bake their English
// captions into the shape bitmap, so the text hooks never see them. Instead of
// painting a caption OVER the bitmap (which looks like a sticker), this module
// rebuilds the shape: it LCW-decompresses frame 0, erases the baked English
// ink, draws the Chinese caption into the same pixel box from the CKF font,
// LCW-recompresses it, and hands the game a brand new shape block. The game
// then draws native Chinese with its own CC_Draw_Shape path.
#ifndef VC_I18N_SHP_ZH_H
#define VC_I18N_SHP_ZH_H

#include <cstdint>

namespace shp_zh {

// Rebuild `orig` (a KeyFrame SHP loaded by the game) so that frame 0's baked
// caption is replaced by `utf8_text`. Returns a heap block owned by the caller
// (free with shp_zh::Free), or nullptr on any failure. `max_glyph_px` caps the
// CKF font cell height (10 fits the 16px button band nicely).
void* RebakeButton(const void* orig, const char* utf8_text, int max_glyph_px);

// Rewrites the compressed pixels INSIDE the shape block the game already
// loaded. No pointer is swapped and no text is overlaid, so every later
// decompression / cache / draw path sees the Chinese bitmap. Returns true
// when the block was actually changed.
bool RewriteButtonInPlace(const void* shape, const char* utf8_text,
                          int max_glyph_px);

// Diagnostic: ASCII map of the pixels written by the last successful
// RewriteButtonInPlace call (one '|' per row). Returns a static buffer, do not
// free. Lets the caller log the exact bitmap that was encoded into the SHP.
const char* LastDump();

void Free(void* block);

} // namespace shp_zh

#endif
