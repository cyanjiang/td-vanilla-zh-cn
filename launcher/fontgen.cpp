// 启动器内置字体自动补全模块。
//
// 流程：
//   1. 扫描 i18n/<语言包> 下的译文文件（*.tsv / *.json / *.txt / *.ini），
//      解码 UTF-8（并识别 \uXXXX 转义），收集所有非 ASCII 码点。
//   2. 读取每个 fnt*.ckf，找出译文中需要但字库里没有的字形。
//   3. 用 stb_truetype 从系统 TTF 渲染缺失字形，追加到 CKF 字形表和像素区。
//   4. 写回字体前先备份原字体到 font-backup/，并用签名文件缓存扫描结果。
//
// 设计约束：
//   - 只处理 i18n 语言包目录，不触碰游戏 exe / MIX / 上游源码。
//   - 任何失败都不阻断游戏启动，只写日志并在启动器里提示。
//   - CKF 使用 uncompressed LZ4 block（项目自带解析器与游戏均实测可加载）。

#define NOMINMAX
#include "fontgen.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "3rd/stb_truetype.h"

namespace {

const char kVersion[] = "fontgen-v4";

// stbtt 的 ScaleForPixelHeight(N) 按 em box 缩放，宋体实际墨迹只占约 90%，
// 直接按 lineHeight 缩放会让字形整体缩小一圈、发虚。经验测得放大 1.10 倍
// 后墨迹高度与原点阵字库吻合（"一"=11x1、"中"=10x12）。
const float kScaleBoost = 1.10f;
// 1bit 墨迹阈值：维持 64，配合放大后的 scale 可使笔画保持单像素、不粘连。
const unsigned char kInkThreshold = 64;

// ---------- 通用小工具 ----------------------------------------------------

std::wstring Join(const wchar_t* dir, const wchar_t* name)
{
    std::wstring s(dir ? dir : L"");
    while (!s.empty() && s.back() == L'\\') s.pop_back();
    s += L'\\';
    s += name;
    return s;
}

bool ReadFileBytes(const wchar_t* path, std::vector<unsigned char>& out)
{
    FILE* f = _wfopen(path, L"rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return false; }
    out.resize(static_cast<size_t>(n));
    if (n > 0 && fread(out.data(), 1, static_cast<size_t>(n), f) != static_cast<size_t>(n)) {
        fclose(f);
        return false;
    }
    fclose(f);
    return true;
}

bool WriteFileBytes(const wchar_t* path, const unsigned char* data, size_t n)
{
    FILE* f = _wfopen(path, L"wb");
    if (!f) return false;
    bool ok = (n == 0 || fwrite(data, 1, n, f) == n);
    fclose(f);
    return ok;
}

uint64_t Fnv1a(const void* data, size_t n, uint64_t h = 1469598103934665603ULL)
{
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

void HashWide(uint64_t& h, const std::wstring& s)
{
    h = Fnv1a(s.c_str(), s.size() * sizeof(wchar_t), h);
}

void HashBytes(uint64_t& h, const std::vector<unsigned char>& b)
{
    h = Fnv1a(b.data(), b.size(), h);
}

std::vector<std::wstring> SplitList(const wchar_t* s, const wchar_t* seps)
{
    std::vector<std::wstring> out;
    if (!s) return out;
    std::wstring cur;
    for (const wchar_t* p = s; *p; ++p) {
        if (wcschr(seps, *p)) {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
        } else {
            cur += *p;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

bool FileExistsW(const wchar_t* path)
{
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

std::vector<std::wstring> ListFiles(const wchar_t* dir, const wchar_t* pattern)
{
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(dir, pattern).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) out.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
    return out;
}

bool HasAnyExt(const std::wstring& name, const wchar_t* const* exts)
{
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = name.substr(dot);
    for (int i = 0; exts[i]; ++i) {
        if (_wcsicmp(ext.c_str(), exts[i]) == 0) return true;
    }
    return false;
}

// ---------- 译文码点收集 --------------------------------------------------

int HexVal(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// 扫描原始字节：既解码 UTF-8 正文，也识别 JSON 里的 \uXXXX 转义。
void CollectCodepoints(const std::vector<unsigned char>& b, std::set<uint32_t>& cps)
{
    size_t i = 0, n = b.size();
    if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) i = 3;
    while (i < n) {
        const unsigned char c = b[i];
        if (c < 0x80) {
            // \uXXXX（含简单代理对处理）
            if (c == '\\' && i + 5 < n && b[i + 1] == 'u') {
                uint32_t cp = 0;
                bool ok = true;
                for (int k = 0; k < 4; ++k) {
                    int v = HexVal(b[i + 2 + k]);
                    if (v < 0) { ok = false; break; }
                    cp = (cp << 4) | static_cast<uint32_t>(v);
                }
                if (ok) {
                    if (cp >= 0xD800 && cp <= 0xDBFF && i + 11 < n &&
                        b[i + 6] == '\\' && b[i + 7] == 'u') {
                        uint32_t lo = 0;
                        bool ok2 = true;
                        for (int k = 0; k < 4; ++k) {
                            int v = HexVal(b[i + 8 + k]);
                            if (v < 0) { ok2 = false; break; }
                            lo = (lo << 4) | static_cast<uint32_t>(v);
                        }
                        if (ok2 && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            i += 12;
                        } else {
                            i += 6;
                        }
                    } else {
                        i += 6;
                    }
                    if (cp >= 0x80 && cp <= 0x10FFFF) cps.insert(cp);
                    continue;
                }
            }
            ++i;
            continue;
        }
        int len = 0;
        uint32_t cp = 0;
        if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; }
        else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; }
        else { ++i; continue; }
        if (i + len > n) { ++i; continue; }
        bool ok = true;
        for (int k = 1; k < len; ++k) {
            if ((b[i + k] & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (b[i + k] & 0x3F);
        }
        if (ok && cp >= 0x80 && cp <= 0x10FFFF) cps.insert(cp);
        i += len;
    }
}

// ---------- CKF 读写 ------------------------------------------------------

static uint16_t Rd16(const unsigned char* p, size_t o)
{
    return static_cast<uint16_t>(p[o] | (p[o + 1] << 8));
}
static uint32_t Rd32(const unsigned char* p, size_t o)
{
    return static_cast<uint32_t>(p[o]) | (static_cast<uint32_t>(p[o + 1]) << 8)
         | (static_cast<uint32_t>(p[o + 2]) << 16) | (static_cast<uint32_t>(p[o + 3]) << 24);
}
static void Wr16(unsigned char* p, size_t o, unsigned v)
{
    p[o] = static_cast<unsigned char>(v); p[o + 1] = static_cast<unsigned char>(v >> 8);
}
static void Wr32(unsigned char* p, size_t o, unsigned v)
{
    p[o] = static_cast<unsigned char>(v);
    p[o + 1] = static_cast<unsigned char>(v >> 8);
    p[o + 2] = static_cast<unsigned char>(v >> 16);
    p[o + 3] = static_cast<unsigned char>(v >> 24);
}

bool Lz4Block(const unsigned char* ip, size_t size, std::vector<unsigned char>& out)
{
    size_t i = 0;
    while (i < size) {
        unsigned token = ip[i++];
        size_t lit = token >> 4;
        if (lit == 15) {
            while (i < size) {
                unsigned v = ip[i++];
                lit += v;
                if (v != 255) break;
            }
        }
        if (lit > size - i) return false;
        out.insert(out.end(), ip + i, ip + i + lit);
        i += lit;
        if (i >= size) break;
        if (i + 2 > size) return false;
        size_t off = ip[i] | (ip[i + 1] << 8);
        i += 2;
        if (!off || off > out.size()) return false;
        size_t m = token & 15;
        if (m == 15) {
            while (i < size) {
                unsigned v = ip[i++];
                m += v;
                if (v != 255) break;
            }
        }
        m += 4;
        size_t st = out.size() - off;
        out.reserve(out.size() + m);
        for (size_t n = 0; n < m; ++n) out.push_back(out[st + n]);
    }
    return true;
}

bool Lz4Frame(const unsigned char* src, size_t size, std::vector<unsigned char>& out)
{
    if (size < 7 || Rd32(src, 0) != 0x184D2204u) return false;
    unsigned flg = src[4];
    if ((flg >> 6) != 1) return false;
    size_t pos = 6;
    if (flg & 0x08) pos += 8;
    if (flg & 0x01) pos += 4;
    ++pos;
    if (pos > size) return false;
    out.clear();
    while (pos + 4 <= size) {
        unsigned raw = Rd32(src, pos);
        pos += 4;
        if (raw == 0) return !out.empty();
        bool unc = (raw & 0x80000000u) != 0;
        size_t n = raw & 0x7FFFFFFFu;
        if (n > size - pos) return false;
        if (unc) out.insert(out.end(), src + pos, src + pos + n);
        else if (!Lz4Block(src + pos, n, out)) return false;
        pos += n;
    }
    return false;
}

// 用 uncompressed block 重新封装 LZ4 frame —— 格式简单、绝对合法。
void Lz4FrameWrite(const unsigned char* body, size_t size, std::vector<unsigned char>& out)
{
    const unsigned char hdr[6] = { 0x04, 0x22, 0x4D, 0x18, 0x60, 0x40 };
    out.assign(hdr, hdr + 6);
    out.push_back(0x00); // HC（读取端忽略）
    const size_t BLOCK = 65536;
    for (size_t off = 0; off < size; off += BLOCK) {
        size_t n = std::min(BLOCK, size - off);
        unsigned char sz[4];
        Wr32(sz, 0, 0x80000000u | static_cast<unsigned>(n));
        out.insert(out.end(), sz, sz + 4);
        out.insert(out.end(), body + off, body + off + n);
    }
    const unsigned char endm[4] = { 0, 0, 0, 0 };
    out.insert(out.end(), endm, endm + 4);
}

struct RawGlyph
{
    uint32_t cp;
    uint32_t pos;
    unsigned char w, h, adv;
    signed char xoff, yoff;
};

struct RawFont
{
    std::vector<unsigned char> body;
    unsigned char flag = 0, lineH = 0, maxW = 0, spacing = 0;
    uint32_t transparent = 0;
    std::vector<RawGlyph> glyphs;
    size_t dataOff = 0;
};

bool LoadRawFont(const wchar_t* path, RawFont& f)
{
    std::vector<unsigned char> file;
    if (!ReadFileBytes(path, file)) return false;
    if (file.size() < 24 || file[0] != 'C' || file[1] != 'K' || file[2] != 'F') return false;
    if (file[3] != 0) {
        if (!Lz4Frame(file.data() + 4, file.size() - 4, f.body)) return false;
    } else {
        f.body.assign(file.begin() + 4, file.end());
    }
    if (f.body.size() < 20) return false;
    const unsigned char* b = f.body.data();
    f.flag = b[4];
    uint16_t count = Rd16(b, 6);
    f.lineH = b[8]; f.maxW = b[9]; f.spacing = b[10];
    f.transparent = Rd32(b, 12);
    f.dataOff = 20 + static_cast<size_t>(count) * 16;
    if (f.dataOff > f.body.size()) return false;
    f.glyphs.reserve(count);
    for (uint16_t i = 0; i < count; ++i) {
        const unsigned char* c = b + 20 + static_cast<size_t>(i) * 16;
        RawGlyph g;
        g.cp = Rd32(c, 0); g.pos = Rd32(c, 4);
        g.w = c[8]; g.h = c[9]; g.adv = c[10];
        g.xoff = static_cast<signed char>(c[11]);
        g.yoff = static_cast<signed char>(c[12]);
        f.glyphs.push_back(g);
    }
    return true;
}

bool WriteRawFont(const wchar_t* path, const RawFont& f, const std::vector<unsigned char>& pixels)
{
    std::vector<unsigned char> body;
    body.resize(20 + f.glyphs.size() * 16);
    std::memcpy(body.data(), f.body.data(), 20);
    Wr16(body.data(), 6, static_cast<unsigned>(f.glyphs.size()));
    for (size_t i = 0; i < f.glyphs.size(); ++i) {
        unsigned char* c = body.data() + 20 + i * 16;
        std::memset(c, 0, 16);
        Wr32(c, 0, f.glyphs[i].cp);
        Wr32(c, 4, f.glyphs[i].pos);
        c[8] = f.glyphs[i].w; c[9] = f.glyphs[i].h; c[10] = f.glyphs[i].adv;
        c[11] = static_cast<unsigned char>(f.glyphs[i].xoff);
        c[12] = static_cast<unsigned char>(f.glyphs[i].yoff);
    }
    body.insert(body.end(), pixels.begin(), pixels.end());

    std::vector<unsigned char> frame;
    Lz4FrameWrite(body.data(), body.size(), frame);
    std::vector<unsigned char> file;
    const unsigned char hdr[4] = { 'C', 'K', 'F', 1 };
    file.insert(file.end(), hdr, hdr + 4);
    file.insert(file.end(), frame.begin(), frame.end());
    return WriteFileBytes(path, file.data(), file.size());
}

// 从已有 CJK 字形推导新字形的对齐参数（不同字号字体各不相同）。
int Median(std::vector<int> v)
{
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

struct Metrics
{
    int adv;
    int xoff;
    int bottom; // yoff + height
};

Metrics EstimateMetrics(const RawFont& f)
{
    std::vector<int> advs, xoffs, bottoms;
    const int px = f.lineH ? f.lineH : 12;
    for (const RawGlyph& g : f.glyphs) {
        if (g.cp < 0x4E00 || g.cp > 0x9FFF) continue;
        if (g.h < static_cast<unsigned char>(std::max(1, px - 2))) continue;
        advs.push_back(g.adv);
        xoffs.push_back(g.xoff);
        bottoms.push_back(static_cast<int>(g.yoff) + g.h);
    }
    Metrics m;
    m.adv = advs.empty() ? px : Median(advs);
    m.xoff = xoffs.empty() ? 0 : Median(xoffs);
    m.bottom = bottoms.empty() ? px : Median(bottoms);
    return m;
}

// ---------- TTF 渲染 ------------------------------------------------------

struct Face
{
    std::vector<unsigned char> buf;
    stbtt_fontinfo info;
    bool ok = false;
    std::wstring path;
};

bool LoadFace(const std::wstring& path, Face& face)
{
    if (!ReadFileBytes(path.c_str(), face.buf)) return false;
    int off = stbtt_GetFontOffsetForIndex(face.buf.data(), 0);
    if (off < 0) return false;
    if (!stbtt_InitFont(&face.info, face.buf.data(), off)) return false;
    face.ok = true;
    face.path = path;
    return true;
}

struct Bitmap
{
    int w = 0, h = 0;
    std::vector<unsigned char> px;
};

bool RenderGlyph(Face& face, uint32_t cp, int px, Bitmap& out)
{
    int gid = stbtt_FindGlyphIndex(&face.info, static_cast<int>(cp));
    if (!gid) return false;
    float scale = stbtt_ScaleForPixelHeight(&face.info, static_cast<float>(px) * kScaleBoost);
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBox(&face.info, gid, scale, scale, &x0, &y0, &x1, &y1);
    int bw = x1 - x0, bh = y1 - y0;
    if (bw <= 0 || bh <= 0 || bw > 256 || bh > 256) return false;
    out.w = bw; out.h = bh;
    out.px.assign(static_cast<size_t>(bw) * bh, 0);
    stbtt_MakeGlyphBitmap(&face.info, out.px.data(), bw, bh, bw, scale, scale, gid);
    return true;
}

// 用 GDI 从宋体的内嵌点阵（EBDT/EBLC strike）取字形。
// 实测基准字库 fnt12..fnt17 与 SimSun 对应 px 的内嵌 strike 逐点一致
// （206/207 个汉字），因此补入的新字走这条路径才能与原字库风格统一。
// GGO_BITMAP 返回的 1bit 位图在宋体有 strike 的 px（12..17）下自动命中 strike。
bool RenderGlyphGdi(uint32_t cp, int px, Bitmap& out)
{
    if (cp > 0xFFFF) return false; // GetGlyphOutlineW 的 wchar_t 单字路径
    static const MAT2 m2 = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
    static HFONT hf = nullptr;
    static int hfPx = 0;
    if (!hf || hfPx != px) {
        if (hf) DeleteObject(hf);
        hf = CreateFontW(px, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"SimSun");
        hfPx = px;
    }
    if (!hf) return false;

    HDC dc = GetDC(nullptr);
    if (!dc) return false;
    HGDIOBJ old = SelectObject(dc, hf);
    wchar_t ch[2] = { static_cast<wchar_t>(cp), 0 };
    GLYPHMETRICS gm = {};
    DWORD sz = GetGlyphOutlineW(dc, ch[0], GGO_BITMAP, &gm, 0, nullptr, &m2);
    bool ok = false;
    if (sz != GDI_ERROR && sz != 0 && gm.gmBlackBoxX && gm.gmBlackBoxY) {
        std::vector<unsigned char> buf(sz);
        if (GetGlyphOutlineW(dc, ch[0], GGO_BITMAP, &gm, sz, buf.data(), &m2) == sz) {
            int stride = ((static_cast<int>(gm.gmBlackBoxX) + 31) / 32) * 4;
            int bw = static_cast<int>(gm.gmBlackBoxX);
            int bh = static_cast<int>(gm.gmBlackBoxY);
            if (bw > 0 && bh > 0 && bw <= 256 && bh <= 256) {
                out.w = bw; out.h = bh;
                out.px.assign(static_cast<size_t>(bw) * bh, 0);
                // GDI 1bit 位图 MSB-first、行按 DWORD 对齐；转成 0/255 灰度。
                for (int y = 0; y < bh; ++y)
                    for (int x = 0; x < bw; ++x) {
                        unsigned char bit = (buf[static_cast<size_t>(y) * stride + x / 8]
                                             >> (7 - x % 8)) & 1;
                        out.px[static_cast<size_t>(y) * bw + x] = bit ? 0xFF : 0x00;
                    }
                ok = true;
            }
        }
    }
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return ok;
}

// SimSun 只有 12..17px 的 EBDT/EBLC 内嵌 strike。fnt8/9/10/11/20 没有
// 对应 strike：过去直接让 GDI 按目标 px 栅格化轮廓，笔画与原点阵不一致。
// 这里统一取最接近的 strike（小于 12 取 12，大于 17 取 17），再按
// targetPx / strikePx 缩放点阵，保证所有字号都来自宋体内嵌点阵。
int GdiStrikePxForTarget(int px)
{
    if (px < 12) return 12;
    if (px > 17) return 17;
    return px;
}

// 对 1bit 点阵做面积加权缩放，再二值化，避免直接图形栅格化带来的虚边。
bool ScaleStrikeBitmap(const Bitmap& src, int targetPx, int strikePx, Bitmap& out)
{
    if (targetPx == strikePx) {
        out = src;
        return true;
    }
    const double scale = static_cast<double>(targetPx) / static_cast<double>(strikePx);
    int nw = static_cast<int>(src.w * scale + 0.5);
    int nh = static_cast<int>(src.h * scale + 0.5);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    out.w = nw;
    out.h = nh;
    out.px.assign(static_cast<size_t>(nw) * nh, 0);
    for (int y = 0; y < nh; ++y) {
        const double sy0 = static_cast<double>(y) * src.h / nh;
        const double sy1 = static_cast<double>(y + 1) * src.h / nh;
        for (int x = 0; x < nw; ++x) {
            const double sx0 = static_cast<double>(x) * src.w / nw;
            const double sx1 = static_cast<double>(x + 1) * src.w / nw;
            double weight = 0.0, ink = 0.0;
            for (int sy = static_cast<int>(floor(sy0)); sy < static_cast<int>(ceil(sy1)); ++sy) {
                if (sy < 0 || sy >= src.h) continue;
                const double wy = std::min(sy1, static_cast<double>(sy + 1)) - std::max(sy0, static_cast<double>(sy));
                if (wy <= 0.0) continue;
                for (int sx = static_cast<int>(floor(sx0)); sx < static_cast<int>(ceil(sx1)); ++sx) {
                    if (sx < 0 || sx >= src.w) continue;
                    const double wx = std::min(sx1, static_cast<double>(sx + 1)) - std::max(sx0, static_cast<double>(sx));
                    if (wx <= 0.0) continue;
                    const double w = wx * wy;
                    weight += w;
                    if (src.px[static_cast<size_t>(sy) * src.w + sx] > kInkThreshold) ink += w;
                }
            }
            out.px[static_cast<size_t>(y) * nw + x] =
                (weight > 0.0 && ink / weight >= 0.5) ? 0xFF : 0x00;
        }
    }
    return true;
}

// 目标字号 -> 宋体内嵌 strike -> 缩放后的点阵。fnt12..17 原样命中 strike。
bool RenderGlyphFromStrike(uint32_t cp, int targetPx, Bitmap& out)
{
    const int strikePx = GdiStrikePxForTarget(targetPx);
    Bitmap strike;
    if (!RenderGlyphGdi(cp, strikePx, strike)) return false;
    return ScaleStrikeBitmap(strike, targetPx, strikePx, out);
}

// 裁剪到实际墨迹范围，返回裁剪后的 w/h/xoff/yoff 与 3BPP 像素。
void MakeCroppedGlyph(const Bitmap& bm, const Metrics& m, RawGlyph& g,
                      std::vector<unsigned char>& pixels, int maxWidth)
{
    int minX = bm.w, maxX = -1, minY = bm.h, maxY = -1;
    for (int y = 0; y < bm.h; ++y) {
        for (int x = 0; x < bm.w; ++x) {
            if (bm.px[static_cast<size_t>(y) * bm.w + x] > kInkThreshold) {
                minX = std::min(minX, x); maxX = std::max(maxX, x);
                minY = std::min(minY, y); maxY = std::max(maxY, y);
            }
        }
    }
    int gw = maxX - minX + 1, gh = maxY - minY + 1;
    // 字库有 maxWidth 上限；超宽字形必须裁掉右侧多出的列，否则引擎绘制时
    // 可能按 maxWidth 步长推进造成溢出/错位。保留左侧主体。
    if (maxWidth > 0 && gw > maxWidth) gw = maxWidth;
    g.w = static_cast<unsigned char>(gw);
    g.h = static_cast<unsigned char>(gh);
    g.adv = static_cast<unsigned char>(std::max(1, m.adv));
    g.xoff = static_cast<signed char>(std::max(-128, std::min(127, m.xoff)));
    g.yoff = static_cast<signed char>(std::max(-128, std::min(127, m.bottom - gh)));
    g.pos = static_cast<uint32_t>(pixels.size());
    for (int y = 0; y < gh; ++y) {
        for (int x = 0; x < gw; ++x) {
            unsigned char ink = bm.px[static_cast<size_t>(minY + y) * bm.w + (minX + x)] > kInkThreshold ? 0xFF : 0x00;
            pixels.push_back(ink); pixels.push_back(ink); pixels.push_back(ink);
        }
    }
}

// ---------- 日志 ----------------------------------------------------------

void LogLine(const wchar_t* langDir, const wchar_t* fmt, ...)
{
    wchar_t path[MAX_PATH];
    swprintf_s(path, MAX_PATH, L"%s\\fontgen.log", langDir);
    FILE* f = _wfopen(path, L"a");
    if (!f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fwprintf(f, L"%04d-%02d-%02d %02d:%02d:%02d ",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    va_list ap;
    va_start(ap, fmt);
    vfwprintf(f, fmt, ap);
    va_end(ap);
    fputwc(L'\n', f);
    fclose(f);
}

void ReadIniString(const wchar_t* iniPath, const wchar_t* key, const wchar_t* def,
                   wchar_t* out, DWORD n)
{
    out[0] = 0;
    if (iniPath && *iniPath)
        GetPrivateProfileStringW(L"Launcher", key, def, out, n, iniPath);
    else
        wcscpy_s(out, n, def);
}

// 按 ini > 环境变量 > 默认顺序解析 TTF（默认 simsun → simhei → msyh → arial）。
std::vector<Face> ResolveFaces(const wchar_t* iniPath)
{
    std::vector<std::wstring> ttfPaths;
    wchar_t iniTtf[2048] = { 0 };
    ReadIniString(iniPath, L"FontTtf", L"", iniTtf, 2048);
    for (const std::wstring& s : SplitList(iniTtf, L";|")) ttfPaths.push_back(s);
    wchar_t envTtf[2048] = { 0 };
    if (GetEnvironmentVariableW(L"VC_I18N_TTF", envTtf, 2048) > 0) {
        for (const std::wstring& s : SplitList(envTtf, L";|")) ttfPaths.push_back(s);
    }
    const wchar_t* defaults[] = {
        L"C:\\Windows\\Fonts\\simsun.ttc",
        L"C:\\Windows\\Fonts\\simhei.ttf",
        L"C:\\Windows\\Fonts\\msyh.ttc",
        L"C:\\Windows\\Fonts\\arial.ttf",
        nullptr
    };
    for (int i = 0; defaults[i]; ++i) ttfPaths.push_back(defaults[i]);

    std::vector<Face> faces;
    for (const std::wstring& p : ttfPaths) {
        if (!FileExistsW(p.c_str())) continue;
        bool dup = false;
        for (const Face& f : faces) {
            if (_wcsicmp(f.path.c_str(), p.c_str()) == 0) { dup = true; break; }
        }
        if (dup) continue;
        Face f;
        if (LoadFace(p, f)) faces.push_back(std::move(f));
    }
    return faces;
}

std::vector<std::wstring> CollectTransFiles(const wchar_t* langDir)
{
    const wchar_t* transExts[] = { L".tsv", L".json", L".txt", L".ini", nullptr };
    std::vector<std::wstring> trans;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(langDir, L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring n = fd.cFileName;
            if (!HasAnyExt(n, transExts)) continue;
            if (_wcsicmp(n.c_str(), L"fontgen.log") == 0) continue;
            trans.push_back(n);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        std::sort(trans.begin(), trans.end());
    }
    return trans;
}

std::set<uint32_t> CollectRequired(const wchar_t* langDir, const std::vector<std::wstring>& trans)
{
    std::set<uint32_t> cps;
    for (const std::wstring& n : trans) {
        std::vector<unsigned char> b;
        if (ReadFileBytes(Join(langDir, n.c_str()).c_str(), b)) CollectCodepoints(b, cps);
    }
    return cps;
}

uint64_t ComputeSig(const wchar_t* langDir, const std::vector<std::wstring>& trans,
                    const std::vector<std::wstring>& fonts, const std::vector<Face>& faces)
{
    uint64_t sig = Fnv1a(kVersion, std::strlen(kVersion));
    for (const std::wstring& n : trans) {
        HashWide(sig, n);
        std::vector<unsigned char> b;
        if (ReadFileBytes(Join(langDir, n.c_str()).c_str(), b)) HashBytes(sig, b);
    }
    for (const std::wstring& n : fonts) HashWide(sig, n);
    for (const Face& f : faces) {
        HashWide(sig, f.path);
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (GetFileAttributesExW(f.path.c_str(), GetFileExInfoStandard, &a)) {
            sig = Fnv1a(&a.ftLastWriteTime, sizeof(a.ftLastWriteTime), sig);
            sig = Fnv1a(&a.nFileSizeLow, sizeof(a.nFileSizeLow), sig);
        }
    }
    return sig;
}

void SigText(uint64_t sig, wchar_t* out, size_t n)
{
    swprintf_s(out, n, L"%016llx", static_cast<unsigned long long>(sig));
}

bool SaveSig(const wchar_t* langDir, const wchar_t* sigText)
{
    std::wstring p = Join(langDir, L".fontgen.sig");
    FILE* f = _wfopen(p.c_str(), L"w");
    if (!f) return false;
    fwprintf(f, L"%s\n", sigText);
    fclose(f);
    return true;
}

// 为重建准备时间戳备份目录（不会覆盖已有备份）。
std::wstring MakeBackupDir(const wchar_t* langDir)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t name[96];
    swprintf_s(name, 96, L"font-backup-pre-rebuild-%04d%02d%02d-%02d%02d%02d",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::wstring dir = Join(langDir, name);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

} // namespace

// ---------- 对外入口 ------------------------------------------------------

FontGenResult FontGen_Ensure(const wchar_t* langDir, const wchar_t* iniPath, bool forceArg)
{
    FontGenResult r;
    if (!langDir || !*langDir || !FileExistsW(langDir)) {
        swprintf_s(r.detail, 512, L"语言包目录不存在");
        r.ok = false;
        return r;
    }

    wchar_t mode[64] = { 0 };
    ReadIniString(iniPath, L"FontGen", L"auto", mode, 64);
    if (_wcsicmp(mode, L"off") == 0) return r; // 用户显式关闭

    const bool force = forceArg || _wcsicmp(mode, L"force") == 0;
    r.ran = true;

    // 1. TTF 候选：ini > 环境变量 > 默认顺序（simsun → simhei → msyh → arial）
    std::vector<Face> faces = ResolveFaces(iniPath);
    if (faces.empty()) {
        r.ok = false;
        swprintf_s(r.detail, 512, L"找不到可用的中文 TTF 字体（可用 FontTtf 指定）");
        LogLine(langDir, L"FAIL: no usable TTF; langDir=[%s]", langDir);
        return r;
    }

    // 2. 字体与译文清单
    std::vector<std::wstring> fonts = ListFiles(langDir, L"fnt*.ckf");
    if (fonts.empty()) {
        r.ok = false;
        swprintf_s(r.detail, 512, L"语言包中没有 fnt*.ckf");
        LogLine(langDir, L"FAIL: no fnt*.ckf");
        return r;
    }
    const wchar_t* transExts[] = { L".tsv", L".json", L".txt", L".ini", nullptr };
    std::vector<std::wstring> trans;
    {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(Join(langDir, L"*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::wstring n = fd.cFileName;
                if (!HasAnyExt(n, transExts)) continue;
                if (_wcsicmp(n.c_str(), L"fontgen.log") == 0) continue;
                trans.push_back(n);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
            std::sort(trans.begin(), trans.end());
        }
    }

    std::set<uint32_t> required;
    for (const std::wstring& n : trans) {
        std::vector<unsigned char> b;
        if (ReadFileBytes(Join(langDir, n.c_str()).c_str(), b)) CollectCodepoints(b, required);
    }
    r.requiredCps = static_cast<int>(required.size());

    // 3. 签名缓存：译文内容 + 字体清单 + TTF 元信息 + 版本号。
    //    字体清单只取文件名（不取 mtime），补字后签名保持稳定。
    wchar_t sigText[32];
    SigText(ComputeSig(langDir, trans, fonts, faces), sigText, 32);
    std::wstring sigPath = Join(langDir, L".fontgen.sig");
    if (!force && FileExistsW(sigPath.c_str())) {
        FILE* f = _wfopen(sigPath.c_str(), L"r");
        if (f) {
            wchar_t old[64] = { 0 };
            if (fgetws(old, 64, f)) {
                if (wcsncmp(old, sigText, 16) == 0) {
                    fclose(f);
                    LogLine(langDir, L"SKIP: signature unchanged, cps=%d fonts=%zu",
                            r.requiredCps, fonts.size());
                    return r;
                }
            }
            fclose(f);
        }
    }

    // 4. 首次写入前备份原始字体（不覆盖已有备份）。
    std::wstring backupDir = Join(langDir, L"font-backup");
    bool backupReady = false;
    for (const std::wstring& n : fonts) {
        std::wstring live = Join(langDir, n.c_str());
        std::wstring bk = Join(backupDir.c_str(), n.c_str());
        if (FileExistsW(bk.c_str())) continue;
        if (!backupReady) {
            CreateDirectoryW(backupDir.c_str(), nullptr);
            backupReady = true;
        }
        CopyFileW(live.c_str(), bk.c_str(), TRUE);
    }

    // 5. 逐字体补字
    int totalAdded = 0, written = 0;
    for (const std::wstring& n : fonts) {
        std::wstring path = Join(langDir, n.c_str());
        RawFont font;
        if (!LoadRawFont(path.c_str(), font)) {
            LogLine(langDir, L"WARN: cannot parse %s", n.c_str());
            continue;
        }
        ++r.fontsScanned;

        std::set<uint32_t> have;
        for (const RawGlyph& g : font.glyphs) have.insert(g.cp);
        std::vector<uint32_t> missing;
        for (uint32_t cp : required) {
            if (!have.count(cp)) missing.push_back(cp);
        }
        if (missing.empty()) continue;

        const Metrics m = EstimateMetrics(font);
        std::vector<unsigned char> pixels(font.body.begin() + font.dataOff, font.body.end());
        int added = 0;
        for (uint32_t cp : missing) {
            const int px = font.lineH ? font.lineH : 12;
            Bitmap bm;
            // 优先用宋体内嵌 strike（fnt8/9/10/11/20 取最近 strike 后缩放），
            // 失败再回退 TTF 轮廓。
            bool rendered = RenderGlyphFromStrike(cp, px, bm);
            if (!rendered) {
                for (Face& face : faces) {
                    if (RenderGlyph(face, cp, px, bm)) {
                        rendered = true;
                        break;
                    }
                }
            }
            if (!rendered) {
                LogLine(langDir, L"WARN: U+%04X has no glyph in GDI strike or TTF", cp);
                continue;
            }
            RawGlyph g = {};
            g.cp = cp;
            MakeCroppedGlyph(bm, m, g, pixels, font.maxW);
            font.glyphs.push_back(g);
            ++added;
        }
        if (!added) continue;

        std::wstring tmp = path + L".fontgen.tmp";
        if (!WriteRawFont(tmp.c_str(), font, pixels)) {
            LogLine(langDir, L"FAIL: write temp for %s", n.c_str());
            DeleteFileW(tmp.c_str());
            continue;
        }
        if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            LogLine(langDir, L"FAIL: replace %s (gle=%lu)", n.c_str(), GetLastError());
            DeleteFileW(tmp.c_str());
            continue;
        }
        totalAdded += added;
        ++written;
        LogLine(langDir, L"FIX %s: +%d glyphs (%zu -> %zu)",
                n.c_str(), added, have.size(), font.glyphs.size());
    }

    r.glyphsAdded = totalAdded;
    r.fontsWritten = written;
    LogLine(langDir, L"DONE ok=1 cps=%d fonts=%d written=%d added=%d sig=%s",
            r.requiredCps, r.fontsScanned, written, totalAdded, sigText);

    // 6. 保存签名（即使没有补字也保存，避免每次重新扫描）
    FILE* sf = _wfopen(sigPath.c_str(), L"w");
    if (sf) {
        fwprintf(sf, L"%s\n", sigText);
        fclose(sf);
    } else {
        r.ok = false;
        swprintf_s(r.detail, 512, L"无法写入签名缓存（字体已更新）");
    }
    return r;
}

// ---------- 以基准字库生成（界面按钮路径） --------------------------------
// 把 <语言包>\font-base\fnt*.ckf 恢复为工作字库，再扫描译文只补缺失字形。
// 这样字形的大小和笔画粗细完全沿用基准（原厂）点阵，不会被 TTF 重渲改变。
FontGenResult FontGen_FromBase(const wchar_t* langDir, const wchar_t* iniPath)
{
    FontGenResult r;
    if (!langDir || !*langDir || !FileExistsW(langDir)) {
        swprintf_s(r.detail, 512, L"语言包目录不存在");
        r.ok = false;
        return r;
    }

    const std::wstring baseDir = Join(langDir, L"font-base");
    std::vector<std::wstring> baseFonts = ListFiles(baseDir.c_str(), L"fnt*.ckf");
    if (baseFonts.empty()) {
        swprintf_s(r.detail, 512, L"缺少基准字库：%s\\font-base\\fnt*.ckf", langDir);
        r.ok = false;
        LogLine(langDir, L"FAIL: no base fonts under font-base");
        return r;
    }

    r.ran = true;
    const std::wstring backup = MakeBackupDir(langDir);
    LogLine(langDir, L"=== FROM BASE START === base=%s backup=%s",
            baseDir.c_str(), backup.c_str());

    int restored = 0;
    for (const std::wstring& n : baseFonts) {
        const std::wstring src = Join(baseDir.c_str(), n.c_str());
        const std::wstring live = Join(langDir, n.c_str());
        if (FileExistsW(live.c_str()))
            CopyFileW(live.c_str(), Join(backup.c_str(), n.c_str()).c_str(), FALSE);
        if (!CopyFileW(src.c_str(), live.c_str(), FALSE)) {
            LogLine(langDir, L"FAIL: restore %s (gle=%lu)", n.c_str(), GetLastError());
            r.ok = false;
            swprintf_s(r.detail, 512, L"恢复基准字库失败：%s", n.c_str());
            return r;
        }
        ++restored;
    }
    LogLine(langDir, L"BASE restored=%d from %s", restored, baseDir.c_str());

    // 以恢复后的基准字库为模板，只补译文里新增的字形。
    FontGenResult add = FontGen_Ensure(langDir, iniPath, true);
    r.fontsScanned = add.fontsScanned;
    r.fontsWritten = restored;
    r.glyphsAdded = add.glyphsAdded;
    r.requiredCps = add.requiredCps;
    if (!add.ok) {
        r.ok = false;
        wcscpy_s(r.detail, 512, add.detail);
    }
    LogLine(langDir, L"=== FROM BASE DONE === ok=%d restored=%d added=%d",
            r.ok ? 1 : 0, restored, r.glyphsAdded);
    return r;
}

// ---------- 全量重建 ------------------------------------------------------

FontGenResult FontGen_Rebuild(const wchar_t* langDir, const wchar_t* iniPath)
{
    FontGenResult r;
    if (!langDir || !*langDir || !FileExistsW(langDir)) {
        swprintf_s(r.detail, 512, L"语言包目录不存在");
        r.ok = false;
        return r;
    }
    r.ran = true;
    LogLine(langDir, L"=== REBUILD START ===");

    std::vector<Face> faces = ResolveFaces(iniPath);
    if (faces.empty()) {
        r.ok = false;
        swprintf_s(r.detail, 512, L"找不到可用的 TTF 字体（可用 FontTtf 指定）");
        LogLine(langDir, L"FAIL: no usable TTF");
        return r;
    }
    for (const Face& f : faces) LogLine(langDir, L"TTF order: %s", f.path.c_str());

    std::vector<std::wstring> fonts = ListFiles(langDir, L"fnt*.ckf");
    if (fonts.empty()) {
        r.ok = false;
        swprintf_s(r.detail, 512, L"语言包中没有 fnt*.ckf");
        LogLine(langDir, L"FAIL: no fnt*.ckf");
        return r;
    }
    std::vector<std::wstring> trans = CollectTransFiles(langDir);
    std::set<uint32_t> required = CollectRequired(langDir, trans);
    r.requiredCps = static_cast<int>(required.size());

    // 全量重建前把当前字体另存一份，避免误操作无法回退。
    const std::wstring backupDir = MakeBackupDir(langDir);
    LogLine(langDir, L"backup dir: %s", backupDir.c_str());

    int written = 0, totalGlyphs = 0;
    for (const std::wstring& n : fonts) {
        const std::wstring path = Join(langDir, n.c_str());
        CopyFileW(path.c_str(), Join(backupDir.c_str(), n.c_str()).c_str(), FALSE);

        RawFont orig;
        if (!LoadRawFont(path.c_str(), orig)) {
            LogLine(langDir, L"WARN: cannot parse %s", n.c_str());
            continue;
        }
        ++r.fontsScanned;

        std::unordered_map<uint32_t, RawGlyph> oldByCp;
        std::set<uint32_t> cpSet;
        for (const RawGlyph& g : orig.glyphs) { oldByCp[g.cp] = g; cpSet.insert(g.cp); }
        for (uint32_t cp : required) cpSet.insert(cp);
        std::vector<uint32_t> cps(cpSet.begin(), cpSet.end());

        const Metrics m = EstimateMetrics(orig);
        const int px = orig.lineH ? orig.lineH : 12;
        std::vector<RawGlyph> newGlyphs;
        std::vector<unsigned char> newPixels;
        newGlyphs.reserve(cps.size());
        int fromTtf = 0, keptOld = 0, emptyCnt = 0, noGlyph = 0;

        for (uint32_t cp : cps) {
            Bitmap bm;
            bool rendered = RenderGlyphFromStrike(cp, px, bm);
            if (!rendered) {
                for (Face& face : faces) {
                    if (RenderGlyph(face, cp, px, bm)) { rendered = true; break; }
                }
            }
            RawGlyph g = {};
            g.cp = cp;
            auto it = oldByCp.find(cp);

            if (rendered) {
                int minX = bm.w, maxX = -1, minY = bm.h, maxY = -1;
                for (int y = 0; y < bm.h; ++y) {
                    for (int x = 0; x < bm.w; ++x) {
                        if (bm.px[static_cast<size_t>(y) * bm.w + x] > kInkThreshold) {
                            minX = std::min(minX, x); maxX = std::max(maxX, x);
                            minY = std::min(minY, y); maxY = std::max(maxY, y);
                        }
                    }
                }
                if (maxX < 0) {
                    // 空格等空心字形：保留 0 尺寸，不能丢掉码点。
                    g.w = 0; g.h = 0;
                    g.adv = static_cast<unsigned char>(it != oldByCp.end() ? it->second.adv : m.adv);
                    g.xoff = 0; g.yoff = 0;
                    ++emptyCnt;
                } else {
                    int gw = maxX - minX + 1;
                    const int gh = maxY - minY + 1;
                    if (orig.maxW > 0 && gw > orig.maxW) gw = orig.maxW;
                    g.w = static_cast<unsigned char>(gw);
                    g.h = static_cast<unsigned char>(gh);
                    g.adv = static_cast<unsigned char>(it != oldByCp.end() ? it->second.adv : m.adv);
                    g.xoff = static_cast<signed char>(it != oldByCp.end() ? it->second.xoff : m.xoff);
                    int bottom = (it != oldByCp.end())
                        ? static_cast<int>(it->second.yoff) + it->second.h : m.bottom;
                    if (bottom < 1 || bottom > px + 2) bottom = m.bottom;
                    const int yo = std::max(-128, std::min(127, bottom - gh));
                    g.yoff = static_cast<signed char>(yo);
                    g.pos = static_cast<uint32_t>(newPixels.size());
                    for (int y = 0; y < gh; ++y) {
                        for (int x = 0; x < gw; ++x) {
                            unsigned char ink =
                                bm.px[static_cast<size_t>(minY + y) * bm.w + (minX + x)] > kInkThreshold ? 0xFF : 0x00;
                            newPixels.push_back(ink); newPixels.push_back(ink); newPixels.push_back(ink);
                        }
                    }
                }
                ++fromTtf;
            } else if (it != oldByCp.end()) {
                // 所有 TTF 都没有的字形（特殊符号等）：沿用原有点阵，保证不丢字。
                const RawGlyph& o = it->second;
                const size_t start = orig.dataOff + o.pos;
                const size_t len = static_cast<size_t>(o.w) * o.h * 3;
                if (start + len <= orig.body.size()) {
                    g = o;
                    g.pos = static_cast<uint32_t>(newPixels.size());
                    newPixels.insert(newPixels.end(), orig.body.begin() + start, orig.body.begin() + start + len);
                    ++keptOld;
                } else {
                    ++noGlyph;
                    continue;
                }
            } else {
                ++noGlyph;
                LogLine(langDir, L"WARN: U+%04X has no glyph anywhere", cp);
                continue;
            }
            newGlyphs.push_back(g);
        }

        RawFont rebuilt = orig;
        rebuilt.glyphs = newGlyphs;
        const std::wstring tmp = path + L".fontgen.tmp";
        if (!WriteRawFont(tmp.c_str(), rebuilt, newPixels)) {
            LogLine(langDir, L"FAIL: write temp for %s", n.c_str());
            DeleteFileW(tmp.c_str());
            continue;
        }
        if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            LogLine(langDir, L"FAIL: replace %s (gle=%lu)", n.c_str(), GetLastError());
            DeleteFileW(tmp.c_str());
            continue;
        }
        ++written;
        totalGlyphs += static_cast<int>(newGlyphs.size());
        LogLine(langDir, L"REBUILD %s: cps=%zu ttf=%d kept=%d empty=%d skipped=%d (%zu -> %zu)",
                n.c_str(), cps.size(), fromTtf, keptOld, emptyCnt, noGlyph,
                orig.glyphs.size(), newGlyphs.size());
    }

    r.fontsWritten = written;
    r.glyphsAdded = totalGlyphs;
    wchar_t sigText[32];
    const uint64_t sig = ComputeSig(langDir, trans, fonts, faces);
    SigText(sig, sigText, 32);
    if (!SaveSig(langDir, sigText)) {
        r.ok = false;
        swprintf_s(r.detail, 512, L"无法写入签名缓存（字体已重建）");
    }
    LogLine(langDir, L"=== REBUILD DONE ok=%d fonts=%d glyphs=%d sig=%s ===",
            (int)r.ok, written, totalGlyphs, sigText);
    return r;
}
