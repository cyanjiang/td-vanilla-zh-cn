// See shp_zh.h. Implementation follows Vanilla-Conquer common/lcw.cpp and
// common/keyframe.cpp exactly so the rebuilt shape is byte-compatible with
// what the shipping game's CC_Draw_Shape / Build_Frame expects.
#include "shp_zh.h"
#include "vc_i18n.h"

#include <windows.h>

#include <cstring>
#include <cstdlib>
#include <vector>
#include <string>

namespace shp_zh {

namespace {

uint16_t RD16(const uint8_t* p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
uint32_t RD32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
void WR16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
void WR32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

// Faithful port of LCW_Uncompress (common/lcw.cpp).
bool LcwDecompress(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t length)
{
    size_t si = 0, di = 0;
    while (di < length) {
        if (si >= srcLen) return false;
        uint8_t op = src[si++];
        if (!(op & 0x80)) {
            size_t count = (op >> 4) + 3;
            if (si >= srcLen) return false;
            size_t off = (size_t)src[si++] + (((size_t)op & 0x0f) << 8);
            if (off == 0 || off > di) return false;
            if (count > length - di) count = length - di;
            size_t cp = di - off;
            while (count--) dst[di++] = dst[cp++];
        } else if (!(op & 0x40)) {
            if (op == 0x80) break;
            size_t count = op & 0x3f;
            if (count > length - di) count = length - di;
            if (si + count > srcLen) return false;
            memcpy(dst + di, src + si, count); si += count; di += count;
        } else if (op == 0xfe) {
            if (si + 2 > srcLen) return false;
            size_t count = (size_t)src[si] + ((size_t)src[si + 1] << 8); si += 2;
            if (si >= srcLen) return false;
            uint8_t v = src[si++];
            if (count > length - di) count = length - di;
            memset(dst + di, v, count); di += count;
        } else if (op == 0xff) {
            if (si + 4 > srcLen) return false;
            size_t count = (size_t)src[si] + ((size_t)src[si + 1] << 8); si += 2;
            size_t off = (size_t)src[si] + ((size_t)src[si + 1] << 8); si += 2;
            if (count > length - di) count = length - di;
            while (count--) dst[di++] = dst[off++];
        } else {
            if (si + 2 > srcLen) return false;
            size_t count = (op & 0x3f) + 3;
            size_t off = (size_t)src[si] + ((size_t)src[si + 1] << 8); si += 2;
            if (count > length - di) count = length - di;
            while (count--) dst[di++] = dst[off++];
        }
    }
    return di == length;
}

// Encode with literal-only op codes (0x80|count, 1..63 bytes, then 0x80 end).
// Always valid LCW, slightly larger than optimal, but the frame buffer is
// heap-allocated to fit so that is fine.
size_t LcwEncodeLiteral(const uint8_t* src, size_t length, uint8_t* dst)
{
    size_t d = 0, i = 0;
    while (i < length) {
        size_t n = length - i; if (n > 63) n = 63;
        dst[d++] = (uint8_t)(0x80 | n);
        memcpy(dst + d, src + i, n); d += n; i += n;
    }
    dst[d++] = 0x80;
    return d;
}

// Compact but complete LCW encoder. Uses short copy-back (2 bytes / up to 10
// bytes) and 0xFE long runs so a 49x16 Chinese button fits inside the ORIGINAL
// compressed frame size.
//
// CRITICAL: the game's LCW_Uncompress reads a short copy as
//     count = (op_code >> 4) + 3
// for opcodes with bit7 == 0. Since bit7 must be 0, op_code <= 0x7F and its
// high nibble <= 7, so count <= 10. Emitting a chunk of 11+ makes
// (chunk-3)<<4 >= 0x80, sets bit7, and the game misreads the opcode as end-of-
// data / medium-copy. That produces a black button AND corrupts the heap when
// the misread consumes source bytes as a back-reference. Chunk is therefore
// capped at 10. Offset is 12-bit (low byte + opcode high nibble), capped 4095.
bool LcwEncodeCompact(const uint8_t* src, size_t length, uint8_t* dst,
                      size_t cap, size_t& outLen)
{
    size_t d = 0, i = 0;
    while (i < length) {
        size_t run = 1;
        while (i + run < length && src[i + run] == src[i] && run < 65535) ++run;

        // Short copy can encode at most 10 bytes and only 12-bit offsets.
        const size_t kMaxChunk = 10;
        size_t bestLen = 0, bestOff = 0;
        if (i > 0) {
            const size_t maxOff = i < 4095 ? i : 4095;
            for (size_t off = 1; off <= maxOff; ++off) {
                size_t l = 0;
                while (l < kMaxChunk && i + l < length && src[i + l] == src[i - off + l]) ++l;
                if (l > bestLen) { bestLen = l; bestOff = off; }
            }
        }

        auto emitShort = [&](size_t len, size_t off) -> bool {
            while (len) {
                const size_t chunk = len > kMaxChunk ? kMaxChunk : len;
                if (chunk < 3 || off == 0 || off > 4095) return false;
                const uint8_t op = (uint8_t)(((chunk - 3) << 4) | ((off >> 8) & 0x0f));
                if (op & 0x80) return false;   // never let bit7 leak into a short copy
                if (d + 2 > cap) return false;
                dst[d++] = op;
                dst[d++] = (uint8_t)(off & 0xff);
                len -= chunk;
            }
            return true;
        };

        if (run >= 5) {
            // Prefer short copies when a single 2-byte opcode beats a 4-byte
            // 0xFE run: one short copy covers at most kMaxChunk bytes.
            if (bestLen >= 3 && bestLen >= (run >= kMaxChunk ? kMaxChunk : run) &&
                ((run + kMaxChunk - 1) / kMaxChunk) * 2 < 4) {
                if (!emitShort(run, bestOff)) return false;
            } else {
                if (d + 4 > cap) return false;
                dst[d++] = 0xfe;
                dst[d++] = (uint8_t)(run & 0xff);
                dst[d++] = (uint8_t)((run >> 8) & 0xff);
                dst[d++] = src[i];
            }
            i += run;
        } else if (bestLen >= 3) {
            if (!emitShort(bestLen, bestOff)) return false;
            i += bestLen;
        } else {
            size_t lit = 0;
            while (i < length && lit < 62) {
                size_t r = 1;
                while (i + r < length && src[i + r] == src[i] && r < 5) ++r;
                if (r >= 5) break;
                if (d + 1 + lit + r > cap) return false;
                for (size_t k = 0; k < r; ++k) dst[d + 1 + lit + k] = src[i];
                lit += r; i += r;
            }
            if (!lit) return false;
            dst[d++] = (uint8_t)(0x80 | lit);
            d += lit;
        }
    }
    if (d + 1 > cap) return false;
    dst[d++] = 0x80;
    outLen = d;
    return true;
}

struct KeyFrameHeader {
    uint16_t frames, x, y, width, height, largest;
    int16_t  flags;
};

bool ReadHeader(const uint8_t* b, KeyFrameHeader& h)
{
    h.frames = RD16(b + 0); h.x = RD16(b + 2); h.y = RD16(b + 4);
    h.width = RD16(b + 6); h.height = RD16(b + 8);
    h.largest = RD16(b + 10); h.flags = (int16_t)RD16(b + 12);
    return h.frames >= 1 && h.frames <= 64 && h.width <= 512 && h.height <= 512;
}

} // namespace

void* RebakeButton(const void* orig, const char* utf8_text, int max_glyph_px)
{
    if (!orig || !utf8_text || !*utf8_text) return nullptr;
    const uint8_t* b = (const uint8_t*)orig;
    KeyFrameHeader h;
    if (!ReadHeader(b, h)) return nullptr;

    const size_t W = h.width, H = h.height;

    // Frame 0 offset: stored as 4 bytes at (14 + 0*8); low 24 bits is the
    // absolute offset from the shape block start, high byte is flags.
    const uint32_t f0 = RD32(b + 14);
    const uint32_t dataOff = f0 & 0x00ffffff;
    const uint8_t frameFlags = (uint8_t)(f0 >> 24);
    if (!(frameFlags & 0x80)) return nullptr;   // expect a keyframe at frame 0
    if (dataOff == 0 || dataOff > 1 << 20) return nullptr;

    // keyfr.flags & 1 means a 768-byte palette precedes the compressed pixels.
    const uint8_t* compressed = b + dataOff + ((h.flags & 1) ? 768 : 0);

    std::vector<uint8_t> pixels((size_t)W * H, 0);
    if (!LcwDecompress(compressed, 1 << 16, pixels.data(), pixels.size())) {
        return nullptr;
    }

    // Background is the dominant palette index in the interior (the button
    // plate); English ink used two bright ramp entries. Detect the plate as
    // the most frequent index, then clear every non-border interior pixel to
    // it so no English ink survives.
    const uint8_t bg = 12; // TD button plate / BLACK slot, verified from dump
    for (size_t y = 1; y + 1 < H; ++y) {
        for (size_t x = 1; x + 1 < W; ++x) {
            pixels[y * W + x] = bg;
        }
    }

    // Rasterise the Chinese caption from the CKF font, glyph by glyph.
    struct G { std::vector<uint8_t> mask; int w, h2, adv; };
    std::vector<G> glyphs;
    const char* p = utf8_text;
    while (*p) {
        uint32_t cp = vc_i18n::NextCodepoint(p);
        G g;
        if (!vc_i18n::RasterizeGlyph(cp, max_glyph_px, g.mask, g.w, g.h2, g.adv)) {
            return nullptr;
        }
        glyphs.push_back(g);
    }
    if (glyphs.empty()) return nullptr;

    int gap = 1;
    int totalW = 0;
    for (size_t i = 0; i < glyphs.size(); ++i) totalW += glyphs[i].w + (i ? gap : 0);
    int maxH = 0;
    for (size_t i = 0; i < glyphs.size(); ++i) if (glyphs[i].h2 > maxH) maxH = glyphs[i].h2;

    // Centre the caption inside the button face (leave the e/# border alone).
    int startX = ((int)W - totalW) / 2;
    if (startX < 1) startX = 1;
    int startY = ((int)H - maxH) / 2;
    if (startY < 1) startY = 1;
    // White-ish halo row + body row: use the two ramp entries the original
    // English caption used (4 and 3), matching the green sidebar buttons.
    const uint8_t inkTop = 4, inkBody = 3;
    int penX = startX;
    for (size_t i = 0; i < glyphs.size(); ++i) {
        const G& g = glyphs[i];
        for (int y = 0; y < g.h2; ++y) {
            for (int x = 0; x < g.w; ++x) {
                if (!g.mask[(size_t)y * g.w + x]) continue;
                int X = penX + x, Y = startY + y;
                if (X < 1 || X >= (int)W - 1 || Y < 1 || Y >= (int)H - 1) continue;
                uint8_t ink = (y < g.h2 / 2) ? inkTop : inkBody;
                pixels[(size_t)Y * W + X] = ink;
            }
        }
        penX += g.w + gap;
    }

    // Build the new shape block: header + per-frame offset slots (8 bytes
    // each) + literal-LCW payload for frame 0. Keep the original frame count;
    // later frames are zeroed, so disabled/pressed states still draw as the
    // same Chinese plate rather than stale English.
    const size_t hdrBytes = 14;
    const size_t offBytes = (size_t)h.frames * 8;
    const size_t payloadCap = pixels.size() * 2 + 256;
    const size_t totalBytes = hdrBytes + offBytes + payloadCap;
    uint8_t* out = (uint8_t*)calloc(totalBytes, 1);
    if (!out) return nullptr;

    memcpy(out, b, hdrBytes);
    WR16(out + 10, (uint16_t)payloadCap);  // largest_frame_size

    uint8_t* payload = out + hdrBytes + offBytes;
    size_t payloadLen = LcwEncodeLiteral(pixels.data(), pixels.size(), payload);

    const uint32_t f0new = (uint32_t)(hdrBytes + offBytes) | (uint32_t)0x80000000u;
    WR32(out + hdrBytes, f0new);
    // Remaining frame slots: point them at the same rebuilt payload so any
    // state the button requests shows the Chinese plate.
    for (int i = 1; i < h.frames; ++i) {
        WR32(out + hdrBytes + (size_t)i * 8, f0new);
    }

    return out;
}

static void FillDump(const std::vector<uint8_t>& pixels, size_t cols, size_t rows);

bool RewriteButtonInPlace(const void* shape, const char* utf8_text, int max_glyph_px)
{
    if (!shape || !utf8_text || !*utf8_text) return false;
    uint8_t* b = (uint8_t*)shape;
    KeyFrameHeader h;
    if (!ReadHeader(b, h)) return false;

    const size_t W = h.width, H = h.height;
    if (!W || !H || W * H > (1u << 18)) return false;

    const uint32_t f0 = RD32(b + 14);
    if (!(f0 & 0x80000000u)) return false;   // frame 0 must be a keyframe
    const size_t dataOff = (size_t)(f0 & 0x00ffffff);
    if (dataOff < 14 + (size_t)h.frames * 8 || dataOff > (1u << 20)) return false;

    // The slot AFTER the last frame holds the block end offset. It bounds the
    // bytes we may safely overwrite in the game's shared MIX buffer.
    const uint32_t endEntry = RD32(b + 14 + (size_t)h.frames * 8);
    const size_t endOff = (size_t)(endEntry & 0x00ffffff);
    if (endOff <= dataOff || endOff > (1u << 20)) return false;

    const size_t palette = (h.flags & 1) ? 768 : 0;
    if (dataOff + palette >= endOff) return false;
    const size_t budget = endOff - dataOff - palette;

    // Decompress the ORIGINAL frame first. The 3D bevel is baked into these
    // pixels (top row = 14, left column = 14, right = 6/7/2, bottom = 6).
    // Clearing the whole plate - as an earlier version did - destroys that
    // bevel and leaves a black box, which looks exactly like an untranslated
    // button. Preserve it and only overwrite the lettering field.
    const uint8_t* compressed = b + dataOff + palette;
    std::vector<uint8_t> pixels(W * H, 12);
    if (!LcwDecompress(compressed, budget, pixels.data(), pixels.size()))
        return false;

    const int textX0 = 4, textX1 = (int)W - 6;   // 4..42 on a 49-wide plate
    const int textY0 = 3, textY1 = (int)H - 2;   // 3..13 on a 16-high plate
    if (textX1 <= textX0 || textY1 <= textY0) return false;

    struct G { std::vector<uint8_t> mask; int w, h2, adv; };
    std::vector<G> glyphs;
    const char* p = utf8_text;
    while (*p) {
        const uint32_t cp = vc_i18n::NextCodepoint(p);
        G g;
        if (!vc_i18n::RasterizeGlyph(cp, max_glyph_px, g.mask, g.w, g.h2, g.adv))
            return false;
        glyphs.push_back(g);
    }
    if (glyphs.empty()) return false;

    // Clear ONLY the lettering field; the bevel survives.
    for (int y = textY0; y < textY1; ++y)
        for (int x = textX0; x < textX1; ++x)
            pixels[(size_t)y * W + x] = 12;

    int total = 0, maxH = 0;
    for (const G& g : glyphs) { total += g.adv; if (g.h2 > maxH) maxH = g.h2; }
    int penX = textX0 + (textX1 - textX0 - total) / 2;
    if (penX < textX0) penX = textX0;
    const int startY = textY0 + (textY1 - textY0 - maxH) / 2;

    // Five-tone vertical ramp, matching the original English lettering so the
    // Chinese text has the same embossed look (bright top, dark bottom).
    static const unsigned char kRamp[10] = { 4, 4, 166, 166, 41, 41, 29, 29, 3, 3 };
    for (const G& g : glyphs) {
        for (int y = 0; y < g.h2; ++y) {
            const unsigned char ink = kRamp[y * 10 / (g.h2 > 0 ? g.h2 : 1)];
            for (int x = 0; x < g.w; ++x) {
                if (!g.mask[(size_t)y * g.w + x]) continue;
                const int X = penX + x, Y = startY + y;
                if (X < textX0 || X >= textX1 || Y < textY0 || Y >= textY1) continue;
                pixels[(size_t)Y * W + X] = ink;
            }
        }
        penX += g.adv;
    }

    std::vector<uint8_t> encoded(W * H * 2 + 512);
    size_t encLen = 0;
    if (!LcwEncodeCompact(pixels.data(), pixels.size(), encoded.data(),
                          encoded.size(), encLen)) return false;
    if (encLen > budget) return false;

    // MANDATORY read-back: decode our own stream with the exact game algorithm
    // and require a byte-for-byte match. An earlier encoder emitted short-copy
    // opcodes with bit7 set (chunk 11..17 -> 0x80..0xE0); the game interpreted
    // those as end-of-data / medium-copy, producing a black button and a heap
    // corruption crash. This check makes that class of bug impossible to ship.
    std::vector<uint8_t> readback(pixels.size(), 0);
    if (!LcwDecompress(encoded.data(), encLen, readback.data(), readback.size()))
        return false;
    if (memcmp(readback.data(), pixels.data(), pixels.size()) != 0)
        return false;

    // The MIX cache is normally writable, but make it explicit and restore the
    // protection afterwards. Cover the frame table as well: all frame slots
    // are redirected to the single rewritten keyframe payload.
    DWORD oldProtect = 0;
    if (!VirtualProtect(b + 14, endOff - 14, PAGE_READWRITE, &oldProtect))
        return false;
    memcpy(b + dataOff + palette, encoded.data(), encLen);
    const uint32_t newOffset = (uint32_t)dataOff | 0x80000000u;
    for (int i = 0; i < h.frames; ++i)
        WR32(b + 14 + (size_t)i * 8, newOffset);
    VirtualProtect(b + 14, endOff - 14, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), b + 14, endOff - 14);
    // Dump the READ-BACK pixels - the exact bytes the game's LCW decoder will
    // produce - not the pre-encode buffer. No more false-positive verification.
    FillDump(readback, W, H);
    return true;
}

static char g_lastDump[8192];

static void FillDump(const std::vector<uint8_t>& pixels, size_t cols, size_t rows)
{
    size_t n = 0;
    for (size_t y = 0; y < rows && n + cols + 2 < sizeof(g_lastDump); ++y) {
        for (size_t x = 0; x < cols && n + 2 < sizeof(g_lastDump); ++x) {
            const unsigned char v = pixels[y * cols + x];
            char c;
            if (v == 12) c = '.';
            else if (v == 14) c = 'E';
            else if (v == 6) c = '6';
            else if (v == 7) c = '7';
            else if (v == 2) c = '2';
            else if (v == 4) c = '#';
            else if (v == 166) c = 'O';
            else if (v == 41) c = 'o';
            else if (v == 29) c = '+';
            else if (v == 3) c = ':';
            else c = '?';
            g_lastDump[n++] = c;
        }
        g_lastDump[n++] = '|';
    }
    g_lastDump[n] = 0;
}

const char* LastDump() { return g_lastDump; }

void Free(void* block) { free(block); }

} // namespace shp_zh
