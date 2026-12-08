#include "symbols.h"
#include "td_signatures.h"
#include <windows.h>
#include <cstring>
#include <cstdio>
#include <cstdlib>

// ---------------------------------------------------------------------------
// Universal profile file support (route 1: auto-adaptation).
//
// The launcher's scanner writes vc_hooks_<ts>_<img>.txt next to the DLL with
// RVA values discovered by compiler-agnostic analysis. If such a file exists
// for the current exe fingerprint, it takes priority over built-in profiles,
// so a freshly compiled exe can be localised without ever editing C++.
//
// Format (one key=value per line, '#' comments, hex values with 0x):
//   ColorXlat=0x207900
//   FontHeight=0x207a01
//   BufferPrint=0x181f40
//   bpPatchSize=19
//   StringPixelWidth=0x1819e0
//   swPatchSize=19
//   CharPixelWidth=0x...        (optional)
//   cwPatchSize=14
//   ForceCD=0x...               (optional)
//   ProgEnd=0x...               (optional)
//   BGMessageBox=0x...          (optional)
//   bgPatchSize=16
// ---------------------------------------------------------------------------
static uint64_t ParseHexValue(const char* s)
{
    while (*s == ' ' || *s == '\t') ++s;
    return strtoull(s, nullptr, 0);
}

// Read a "key=value" profile for this exe. Returns true when the mandatory
// fields (ColorXlat, FontHeight, BufferPrint, StringPixelWidth) were found.
static bool LoadProfileFile(uint32_t ts, uint32_t img, uint64_t moduleBase,
                            GameSymbols& out)
{
    char path[MAX_PATH];
    HMODULE hDll = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&LoadProfileFile), &hDll);
    GetModuleFileNameA(hDll, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (slash) *(slash + 1) = 0; else path[0] = 0;

    char file[MAX_PATH];
    snprintf(file, MAX_PATH, "%svc_hooks_%08x_%08x.txt", path, ts, img);
    FILE* f = fopen(file, "r");
    if (!f) return false;

    bool haveXlat = false, haveFh = false, haveBP = false, haveSW = false;
    char line[256];
    uint64_t xlat = 0, fh = 0, bp = 0, sw = 0, cw = 0, cd = 0, pe = 0, bg = 0;
    int bpPatch = 19, swPatch = 19, cwPatch = 0, bgPatch = 0;
    // True-fix hooks from the launcher's universal profile file.
    uint64_t es = 0, cc = 0, mr = 0, hr = 0, sp = 0, bf = 0, tb = 0, tbd = 0, frh = 0;
    uint64_t ib = 0; int ibPatch = 0;
    uint64_t pm = 0, vq = 0, vqpal = 0, vqaOpen = 0, vqaPlay = 0;
    int esPatch = 0, ccPatch = 0, mrPatch = 0, hrPatch = 0;
    int spPatch = 0, bfPatch = 0, tbPatch = 0, tbdPatch = 0;
    int pmPatch = 0, vqPatch = 0, vqaOpenPatch = 0, vqaPlayPatch = 0;
    // -1 = full-length patch (MSVC StringPixelWidth has no RIP-relative op in
    // its prolog). >=0 = stop before that offset and use the 12-byte jump
    // (GCC's SW has a RIP-relative mov at +12). NEVER leave this at 0: the
    // launcher-generated profile must carry the value explicitly.
    int swRipDisp = -1;

    while (fgets(line, sizeof(line), f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '#' || *p == '\n' || *p == '\r' || *p == 0) continue;
        char* eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        // trim key trailing space
        char* kEnd = eq - 1;
        while (kEnd > p && (*kEnd == ' ' || *kEnd == '\t')) *kEnd-- = 0;
        uint64_t v = ParseHexValue(eq + 1);
        if (!strcmp(p, "ColorXlat"))        { xlat = v; haveXlat = true; }
        else if (!strcmp(p, "FontHeight"))  { fh = v;   haveFh = true; }
        else if (!strcmp(p, "BufferPrint")) { bp = v;   haveBP = true; }
        else if (!strcmp(p, "bpPatchSize")) { bpPatch = (int)v; }
        else if (!strcmp(p, "StringPixelWidth")) { sw = v; haveSW = true; }
        else if (!strcmp(p, "swPatchSize")) { swPatch = (int)v; }
        else if (!strcmp(p, "swRipDisp"))   { swRipDisp = (int)v; }
        else if (!strcmp(p, "CharPixelWidth"))   { cw = v; }
        else if (!strcmp(p, "cwPatchSize")) { cwPatch = (int)v; }
        else if (!strcmp(p, "ForceCD"))     { cd = v; }
        else if (!strcmp(p, "ProgEnd"))     { pe = v; }
        else if (!strcmp(p, "BGMessageBox")){ bg = v; }
        else if (!strcmp(p, "bgPatchSize")) { bgPatch = (int)v; }
        else if (!strcmp(p, "IniBrief"))    { ib = v; }
        else if (!strcmp(p, "ibPatch"))     { ibPatch = (int)v; }
        else if (!strcmp(p, "ExtractString")) { es = v; }
        else if (!strcmp(p, "esPatch"))       { esPatch = (int)v; }
        else if (!strcmp(p, "CcDrawShape"))   { cc = v; }
        else if (!strcmp(p, "ccPatch"))       { ccPatch = (int)v; }
        else if (!strcmp(p, "MixRetrieve"))   { mr = v; }
        else if (!strcmp(p, "mrPatch"))       { mrPatch = (int)v; }
        else if (!strcmp(p, "HiresRetrieve")) { hr = v; }
        else if (!strcmp(p, "hrPatch"))       { hrPatch = (int)v; }
        else if (!strcmp(p, "FrameHeight"))   { frh = v; }
        else if (!strcmp(p, "ScorePrintCtor")){ sp = v; }
        else if (!strcmp(p, "spPatch"))       { spPatch = (int)v; }
        else if (!strcmp(p, "BuildFrame"))    { bf = v; }
        else if (!strcmp(p, "bfPatch"))       { bfPatch = (int)v; }
        else if (!strcmp(p, "TextButtonCtor")){ tb = v; }
        else if (!strcmp(p, "tbPatch"))       { tbPatch = (int)v; }
        else if (!strcmp(p, "TextButtonDraw")){ tbd = v; }
        else if (!strcmp(p, "tbdPatch"))      { tbdPatch = (int)v; }
        else if (!strcmp(p, "PlayMovie"))     { pm = v; }
        else if (!strcmp(p, "pmPatch"))       { pmPatch = (int)v; }
        else if (!strcmp(p, "VQCallBack"))    { vq = v; }
        else if (!strcmp(p, "vqPatch"))       { vqPatch = (int)v; }
        else if (!strcmp(p, "VQPalettePtr"))  { vqpal = v; }
        else if (!strcmp(p, "VQAOpen"))       { vqaOpen = v; }
        else if (!strcmp(p, "vqaOpenPatch"))  { vqaOpenPatch = (int)v; }
        else if (!strcmp(p, "VQAPlay"))       { vqaPlay = v; }
        else if (!strcmp(p, "vqaPlayPatch"))  { vqaPlayPatch = (int)v; }
    }
    fclose(f);

    if (!(haveXlat && haveFh && haveBP && haveSW)) return false;

    memset(&out, 0, sizeof(out));
    out.ColorXlat = moduleBase + xlat;
    out.FontHeight = moduleBase + fh;
    out.BufferPrint = moduleBase + bp;
    out.StringPixelWidth = moduleBase + sw;
    out.CharPixelWidth = cw ? moduleBase + cw : 0;
    out.ForceCD = cd ? moduleBase + cd : 0;
    out.ProgEnd = pe ? moduleBase + pe : 0;
    out.BGMessageBox = bg ? moduleBase + bg : 0;
    out.IniBrief = ib ? moduleBase + ib : 0;
    out.ibPatchSize = ibPatch;
    out.bpPatchSize = bpPatch >= 14 ? bpPatch : 19;
    out.swPatchSize = swPatch >= 14 ? swPatch : 19;
    out.swRipDispOffset = (swRipDisp == 0) ? -1 : swRipDisp; // 0 is never valid
    out.cwPatchSize = cwPatch;
    out.bgPatchSize = bgPatch;
    // True-fix hooks (addresses are RVAs relative to moduleBase).
    out.ExtractString   = es  ? moduleBase + es  : 0;  out.extractPatchSize = esPatch;
    out.CcDrawShape     = cc  ? moduleBase + cc  : 0;  out.ccPatchSize      = ccPatch;
    out.MixRetrieve     = mr  ? moduleBase + mr  : 0;  out.mrPatchSize      = mrPatch;
    out.HiresRetrieve   = hr  ? moduleBase + hr  : 0;  out.hrPatchSize      = hrPatch;
    out.FrameHeight     = frh ? moduleBase + frh : 0;
    out.ScorePrintCtor  = sp  ? moduleBase + sp  : 0;  out.spPatchSize      = spPatch;
    out.BuildFrame      = bf  ? moduleBase + bf  : 0;  out.bfPatchSize      = bfPatch;
    out.TextButtonCtor  = tb  ? moduleBase + tb  : 0;  out.tbPatchSize      = tbPatch;
    out.TextButtonDraw  = tbd ? moduleBase + tbd : 0;  out.tbdPatchSize     = tbdPatch;
    out.PlayMovie       = pm  ? moduleBase + pm  : 0;  out.pmPatchSize      = pmPatch;
    out.VQCallBack      = vq  ? moduleBase + vq  : 0;  out.vqPatchSize      = vqPatch;
    out.VQPalettePtr    = vqpal ? moduleBase + vqpal : 0;
    out.VQAOpen         = vqaOpen ? moduleBase + vqaOpen : 0;  out.vqaOpenPatchSize = vqaOpenPatch;
    out.VQAPlay         = vqaPlay ? moduleBase + vqaPlay : 0;  out.vqaPlayPatchSize = vqaPlayPatch;
    out.profile = 8; // external profile file
    // External profiles never carry the hand-verified TD map-caption layout.
    out.tdMapLayoutValid = false;
    out.valid = true;
    return true;
}

// ---------------------------------------------------------------------------
// Known builds. Every entry was extracted from the matching PDB / COFF symbol
// table; the byte signatures are verified before a hook is installed so a
// wrong fingerprint can never patch an arbitrary address.
//
//  ts      = PE TimeDateStamp
//  img     = SizeOfImage
//  bp/sw   = RVA of Buffer_Print / String_Pixel_Width
//  fh      = RVA of the 1-byte FontHeight global
//  xlat    = RVA of ColorXlat[16][16] (Get_Font_Palette_Ptr returns this)
//  bpPatch / swPatch = hook size, ending exactly on an instruction boundary.
// ---------------------------------------------------------------------------
struct Profile {
    uint32_t ts;
    uint32_t img;
    const char* name;
    uint64_t bp, sw, cw, fh, fys, xlat, pe, cd, bg, vp, hp, gp;
    int bpPatch, swPatch, cwPatch, bgPatch;
    int swRipDisp;   // start offset of the RIP-relative instruction in SW prolog, or -1
    uint8_t bpSig[8], swSig[8], cwSig[8], peSig[8], cdSig[8], bgSig[8];
    uint64_t es;     // Extract_String(data, id) for source-level TD id translation
    int esPatch;
    // Shape-overlay / layout hooks (TD 640x400 sidebar and dialogs).
    uint64_t lp, wl, cc, mr, frameh, sp;
    int ccPatch, spPatch;
    uint8_t ccSig[8], spSig[8];
    uint64_t hr;
    int hrPatch, mrPatch;
    uint8_t hrSig[8], mrSig[8];
    // Build_Frame(shape, frame, tempbuffer): decompression point for SHP art.
    uint64_t bf;
    int bfPatch;
    uint8_t bfSig[8];
    // TextButtonClass ctor / Draw_Me: used to fix the three-button WWMessageBox
    // layout after CJK strings shrink the original English button widths.
    uint64_t tbCtor, tbDraw, screenW;
    int tbPatch, tbdPatch;
    uint8_t tbCtorSig[8], tbDrawSig[8];
    // FMV subtitle hooks and the VQA palette pointer global.
    uint64_t pm, vq, vqpal;
    int pmPatch, vqPatch;
    // VQA_Open/VQA_Play: needed to set the subtitle movie slot for movies
    // played directly from a pre-opened handle (choose-side intro), which
    // never go through Play_Movie.
    uint64_t vqaOpen, vqaPlay;
    int vqaOpenPatch, vqaPlayPatch;
};


static const Profile kProfiles[] = {
    // official GitHub release, win-msvc-x86_64, Tiberian Dawn (commit 9103a8e).
    // Fingerprint verified from the actual vanillatd.exe:
    //   ts=0x6afd74be img=0x19a000 sha256[0:16]=1cd629a5f7e76c6c
    // BufferPrint/StringPixelWidth/ColorXlat/FontHeight were confirmed by the
    // compiler-agnostic scanner; the briefing/CD hooks have no unique TD
    // signature yet, so they stay disabled instead of guessing an address.
    {0x6afd74be, 0x19a000, "release-msvc-td",
     0x0c2500, 0x0c2990, 0, 0x107651, 0, 0x107660, 0, 0, 0, 0, 0, 0,
     21, 14, 0, 0, -1,
     {0x48,0x89,0x4c,0x24,0x08,0x55,0x56,0x57},
     {0x48,0x83,0xec,0x08,0x4c,0x8b,0xc9,0x48},
     {0}, {0}, {0}, {0}, 0xc3590, 15,
     0x13a550, 0x103440, 0x33cf0, 0x1d340, 0xbe3b0, 0x858b0,
     17, 19,
     {0x48,0x85,0xC9,0x0F,0x84,0x96,0x02,0x00},
     {0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74}, 0x35670,
     14, 14,
     {0x48,0x89,0x5C,0x24,0x18,0x55,0x48,0x81},
     {0x4C,0x8B,0xDC,0x48,0x81,0xEC,0x68,0x01},
     0xbde50, 17,
     {0x48,0x89,0x5C,0x24,0x20,0x55,0x56,0x57},
     0x9e8b0, 0x9ea30, 0x11fd10, 15, 15,
     {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C},
     {0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74},
     0x37620, 0x38360, 0x136ef0, 18, 15,
     // VQA_Open=0xb6300 (patch 20, boundary after lea rbp,[rcx+0xb8]),
     // VQA_Play=0xb4a40 (patch 15). Verified by call-site analysis:
     // VQA_Play has exactly 3 call sites (Play_Movie + Choose_Side GDI/NOD).
     0xb6300, 0xb4a40, 20, 15},

};

static bool MatchesSig(const uint8_t* code, const uint8_t* sig)
{
    return std::memcmp(code, sig, 8) == 0;
}

// ---------------------------------------------------------------------------
// Byte-signature fallback for builds not in the table.
// mask byte 1 = compare, 0 = ignore (used for short-branch displacements).
// ---------------------------------------------------------------------------
struct Pattern {
    uint8_t bytes[32];
    uint8_t mask[32];
    int len;
    int patch;
};

static Pattern MakePattern(const uint8_t* b, const uint8_t* m, int len, int patch)
{
    Pattern p;
    memset(&p, 0, sizeof(p));
    memcpy(p.bytes, b, len);
    if (m) memcpy(p.mask, m, len); else memset(p.mask, 1, len);
    p.len = len;
    p.patch = patch;
    return p;
}

static uint64_t Scan(const uint8_t* begin, size_t size, const Pattern& p)
{
    if (size < static_cast<size_t>(p.len)) return UINT64_MAX;
    for (size_t i = 0; i + p.len <= size; ++i) {
        bool ok = true;
        for (int j = 0; j < p.len; ++j) {
            if (p.mask[j] && begin[i + j] != p.bytes[j]) { ok = false; break; }
        }
        if (ok) return i;
    }
    return UINT64_MAX;
}

// Exact byte match that must occur EXACTLY ONCE in [begin, begin+size).
// Zero or multiple matches => UINT64_MAX (hook stays disabled). Used for the
// true-fix signatures where a wrong address would corrupt the process.
static uint64_t ScanUnique(const uint8_t* begin, size_t size, const uint8_t* sig, int len)
{
    if (size < static_cast<size_t>(len)) return UINT64_MAX;
    uint64_t found = UINT64_MAX;
    int count = 0;
    for (size_t i = 0; i + static_cast<size_t>(len) <= size; ++i) {
        if (std::memcmp(begin + i, sig, len) == 0) {
            if (++count == 1) found = i;
            if (count > 1) return UINT64_MAX;
        }
    }
    return count == 1 ? found : UINT64_MAX;
}

const char* SymbolProfileName(int profile)
{
    if (profile > 0 && profile <= (int)(sizeof(kProfiles) / sizeof(kProfiles[0])))
        return kProfiles[profile - 1].name;
    if (profile == 7) return "signature-scan";
    if (profile == 8) return "profile-file";
    return "unknown";
}

bool ResolveSymbols(uint64_t moduleBase, GameSymbols& out)
{
    memset(&out, 0, sizeof(out));
    auto* base = reinterpret_cast<uint8_t*>(moduleBase);

    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    if (nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) return false;

    uint32_t ts = nt->FileHeader.TimeDateStamp;
    uint32_t img = nt->OptionalHeader.SizeOfImage;
    int nsec = nt->FileHeader.NumberOfSections;
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);

    // 1) exact build fingerprint FIRST. Known builds (bundled/release MSVC +
    //    GCC) keep their full, hand-verified symbol set: briefing hooks, font
    //    globals, pages and palette. A universal profile written by the
    //    launcher never carries those extras, so letting it win would silently
    //    downgrade a build that already works perfectly.
    for (int i = 0; i < (int)(sizeof(kProfiles) / sizeof(kProfiles[0])); ++i) {
        const Profile& p = kProfiles[i];
        if (p.ts != ts || p.img != img) continue;
        if (!MatchesSig(base + p.bp, p.bpSig) || !MatchesSig(base + p.sw, p.swSig))
            continue;
        if (p.cw && !MatchesSig(base + p.cw, p.cwSig)) continue;
        if (p.bg && !MatchesSig(base + p.bg, p.bgSig)) continue;
        out.BufferPrint = moduleBase + p.bp;
        out.StringPixelWidth = moduleBase + p.sw;
        out.CharPixelWidth = (p.cw && MatchesSig(base + p.cw, p.cwSig)) ? moduleBase + p.cw : 0;
        out.FontHeight = moduleBase + p.fh;
        out.FontYSpacing = p.fys ? moduleBase + p.fys : 0;
        out.ColorXlat = moduleBase + p.xlat;
        out.ProgEnd = (p.pe && MatchesSig(base + p.pe, p.peSig)) ? moduleBase + p.pe : 0;
        out.ForceCD = (p.cd && MatchesSig(base + p.cd, p.cdSig)) ? moduleBase + p.cd : 0;
        out.BGMessageBox = (p.bg && MatchesSig(base + p.bg, p.bgSig)) ? moduleBase + p.bg : 0;
        out.VisiblePage = p.vp ? moduleBase + p.vp : 0;
        out.HiddenPage = p.hp ? moduleBase + p.hp : 0;
        out.GamePalette = p.gp ? moduleBase + p.gp : 0;
        out.bpPatchSize = p.bpPatch;
        out.swPatchSize = p.swPatch;
        out.cwPatchSize = p.cwPatch;
        out.bgPatchSize = p.bgPatch;
        out.swRipDispOffset = p.swRipDisp;
        { // Extract_String signature: test rcx,rcx; je; test edx,edx; js
            static const uint8_t esSig[8] = {0x48,0x85,0xc9,0x74,0x39,0x85,0xd2,0x78};
            out.ExtractString = (p.es && MatchesSig(base + p.es, esSig)) ? moduleBase + p.es : 0;
        }
        out.extractPatchSize = p.esPatch;
        out.LogicPage = p.lp ? moduleBase + p.lp : 0;
        out.WindowList = p.wl ? moduleBase + p.wl : 0;
        out.CcDrawShape = (p.cc && MatchesSig(base + p.cc, p.ccSig)) ? moduleBase + p.cc : 0;
        out.MixRetrieve = (p.mr && MatchesSig(base + p.mr, p.mrSig)) ? moduleBase + p.mr : 0;
        out.HiresRetrieve = (p.hr && MatchesSig(base + p.hr, p.hrSig)) ? moduleBase + p.hr : 0;
        out.FrameHeight = p.frameh ? moduleBase + p.frameh : 0;
        out.ScorePrintCtor = (p.sp && MatchesSig(base + p.sp, p.spSig)) ? moduleBase + p.sp : 0;
        out.BuildFrame = (p.bf && MatchesSig(base + p.bf, p.bfSig)) ? moduleBase + p.bf : 0;
        out.bfPatchSize = p.bfPatch;
        out.TextButtonCtor = (p.tbCtor && MatchesSig(base + p.tbCtor, p.tbCtorSig)) ? moduleBase + p.tbCtor : 0;
        out.TextButtonDraw = (p.tbDraw && MatchesSig(base + p.tbDraw, p.tbDrawSig)) ? moduleBase + p.tbDraw : 0;
        { // FMV hooks: verify the first 8 bytes before patching, like the other detours.
            static const uint8_t pmSig[8] = {0x40,0x53,0x55,0x57,0x48,0x81,0xec,0x40};
            static const uint8_t vqSig[8] = {0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b};
            static const uint8_t voSig[8] = {0x40,0x53,0x55,0x41,0x57,0x48,0x83,0xec};
            static const uint8_t vpSig[8] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c};
            out.PlayMovie  = (p.pm && MatchesSig(base + p.pm, pmSig)) ? moduleBase + p.pm : 0;
            out.VQCallBack = (p.vq && MatchesSig(base + p.vq, vqSig)) ? moduleBase + p.vq : 0;
            out.VQAOpen    = (p.vqaOpen && MatchesSig(base + p.vqaOpen, voSig)) ? moduleBase + p.vqaOpen : 0;
            out.VQAPlay    = (p.vqaPlay && MatchesSig(base + p.vqaPlay, vpSig)) ? moduleBase + p.vqaPlay : 0;
        }
        out.pmPatchSize = p.pmPatch;
        out.vqPatchSize = p.vqPatch;
        out.vqaOpenPatchSize = p.vqaOpenPatch;
        out.vqaPlayPatchSize = p.vqaPlayPatch;
        out.VQPalettePtr = p.vqpal ? moduleBase + p.vqpal : 0;
        out.ScreenWidth = p.screenW ? moduleBase + p.screenW : 0;
        out.tbPatchSize = p.tbPatch;
        out.tbdPatchSize = p.tbdPatch;
        out.ccPatchSize = p.ccPatch;
        out.spPatchSize = p.spPatch;
        out.hrPatchSize = p.hrPatch;
        out.mrPatchSize = p.mrPatch;
        out.profile = i + 1;
        // Legacy field retained for binary compatibility. Map captions are
        // now recognised by English content only, so no build-specific data
        // address is trusted or written.
        out.tdMapLayoutValid = (p.ts == 0x6afd74be && p.img == 0x19a000);
        out.valid = true;
        return true;
    }

    // 1b) external universal profile, for any exe not in the table above.
    //     The launcher writes one per exe fingerprint; it has the mandatory
    //     UI hooks (BP/SW/XLAT/FontHeight) plus optional ProgEnd/ForceCD.
    if (LoadProfileFile(ts, img, moduleBase, out))
        return true;

    // 2) signature scan over executable / data sections
    static const uint8_t bp1[] = {0x48,0x8b,0xc4,0x48,0x89,0x48,0x08,0x57,0x41,0x55,0x41,0x56,0x48,0x81,0xec};
    static const uint8_t bp2[] = {0x48,0x89,0x4c,0x24,0x08,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x57,0x48,0x81,0xec};
    static const uint8_t bp3[] = {0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x57,0x56,0x53,0x48,0x81,0xec};
    static const uint8_t sw1[] = {0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0xd9,0x48,0x85,0xc9,0x75,0x08,0x33,0xc0};
    static const uint8_t sw2[] = {0x48,0x83,0xec,0x08,0x4c,0x8b,0xc9,0x48,0x85,0xc9,0x75,0x07,0x33,0xc0};
    static const uint8_t sw3[] = {0x48,0x85,0xc9,0x74,0x5b,0x0f,0xb6,0x01,0x84,0xc0,0x74,0x54,0x4c,0x8b,0x15};
    static const uint8_t sw3mask[] = {1,1,1,1,0,1,1,1,1,1,1,0,1,1,1};
    static const uint8_t xlat[] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,1,0,0,0};
    static const uint8_t fontw[] = {8,8,0,0,0,0,0,0};

    Pattern bpPatterns[3] = {
        MakePattern(bp1, nullptr, sizeof(bp1), 19),
        MakePattern(bp2, nullptr, sizeof(bp2), 21),
        MakePattern(bp3, nullptr, sizeof(bp3), 19),
    };
    Pattern swPatterns[3] = {
        MakePattern(sw1, nullptr, sizeof(sw1), 14),
        MakePattern(sw2, nullptr, sizeof(sw2), 14),
        MakePattern(sw3, sw3mask, sizeof(sw3), 19),
    };
    Pattern xlatPat = MakePattern(xlat, nullptr, sizeof(xlat), 0);
    Pattern fontwPat = MakePattern(fontw, nullptr, sizeof(fontw), 0);

    uint64_t bpRva = UINT64_MAX, swRva = UINT64_MAX;
    uint64_t xlatRva = UINT64_MAX, fwRva = UINT64_MAX;
    int bpPatch = 0, swPatch = 0, swRip = -1;
    // Signature-discovered true-fix hooks (RVA + patch size), 0 if not found.
    uint64_t fixRva[kTdFixSignatureCount] = {};
    int      fixPatch[kTdFixSignatureCount] = {};

    for (int i = 0; i < nsec; ++i, ++sec) {
        size_t n = sec->Misc.VirtualSize;
        uint8_t* s = base + sec->VirtualAddress;
        bool isCode = (sec->Characteristics & IMAGE_SCN_CNT_CODE) != 0
                   || std::memcmp(sec->Name, ".text", 5) == 0;
        bool isData = std::memcmp(sec->Name, ".data", 5) == 0;

        if (isCode) {
            if (bpRva == UINT64_MAX) {
                for (int k = 0; k < 3; ++k) {
                    uint64_t off = Scan(s, n, bpPatterns[k]);
                    if (off != UINT64_MAX) {
                        bpRva = sec->VirtualAddress + off;
                        bpPatch = bpPatterns[k].patch;
                        break;
                    }
                }
            }
            if (swRva == UINT64_MAX) {
                for (int k = 0; k < 3; ++k) {
                    uint64_t off = Scan(s, n, swPatterns[k]);
                    if (off != UINT64_MAX) {
                        swRva = sec->VirtualAddress + off;
                        swPatch = swPatterns[k].patch;
                        swRip = (k == 2) ? 12 : -1;
                        break;
                    }
                }
            }
            // True-fix hooks: unique 24-byte prolog match only. Storing the
            // patch size alongside keeps the instruction boundary verified on
            // the reference build; a compiler change fails to match and leaves
            // the hook disabled instead of patching a guessed address.
            for (int k = 0; k < kTdFixSignatureCount; ++k) {
                if (fixRva[k]) continue;
                const TdFixSignature& f = kTdFixSignatures[k];
                uint64_t off = ScanUnique(s, n, f.sig, f.sigLen);
                if (off != UINT64_MAX) {
                    fixRva[k] = sec->VirtualAddress + off;
                    fixPatch[k] = f.patchSize;
                }
            }
        }
        if (isData) {
            if (xlatRva == UINT64_MAX) {
                uint64_t off = Scan(s, n, xlatPat);
                if (off != UINT64_MAX) xlatRva = sec->VirtualAddress + off;
            }
            if (xlatRva != UINT64_MAX && fwRva == UINT64_MAX) {
                // FontHeight/FontWidth sit near ColorXlat, but the distance
                // differs between the MSVC and MinGW layouts.
                uint64_t lo = xlatRva > 0x400 ? xlatRva - 0x400 : 0;
                uint64_t hi = xlatRva + 0x400;
                uint64_t beginSec = sec->VirtualAddress;
                uint64_t endSec = beginSec + n;
                if (lo < beginSec) lo = beginSec;
                if (hi > endSec) hi = endSec;
                if (lo < hi) {
                    uint64_t off = Scan(base + lo, static_cast<size_t>(hi - lo), fontwPat);
                    if (off != UINT64_MAX) fwRva = lo + off;
                }
            }
        }
    }

    if (bpRva == UINT64_MAX || swRva == UINT64_MAX ||
        xlatRva == UINT64_MAX || fwRva == UINT64_MAX ||
        bpPatch < 14 || swPatch < 14)
        return false;

    out.BufferPrint = moduleBase + bpRva;
    out.StringPixelWidth = moduleBase + swRva;
    out.FontHeight = moduleBase + fwRva + 1;
    out.ColorXlat = moduleBase + xlatRva;
    out.bpPatchSize = bpPatch;
    out.swPatchSize = swPatch;
    out.swRipDispOffset = swRip;
    // Signature-discovered true-fix hooks (0 = disabled). Map indices to the
    // kTdFixSignatures order: 0 es,1 cc,2 mr,3 hr,4 frh,5 sp,6 bf,7 tb,8 tbd,
    // 9 PlayMovie,10 VQCallBack,11 VQAOpen,12 VQAPlay.
    auto fixAddr = [&](int k) -> uint64_t { return fixRva[k] ? moduleBase + fixRva[k] : 0; };
    out.ExtractString  = fixAddr(0); out.extractPatchSize = fixPatch[0];
    out.CcDrawShape    = fixAddr(1); out.ccPatchSize      = fixPatch[1];
    out.MixRetrieve    = fixAddr(2); out.mrPatchSize      = fixPatch[2];
    out.HiresRetrieve  = fixAddr(3); out.hrPatchSize      = fixPatch[3];
    out.FrameHeight    = fixAddr(4);
    out.ScorePrintCtor = fixAddr(5); out.spPatchSize      = fixPatch[5];
    out.BuildFrame     = fixAddr(6); out.bfPatchSize      = fixPatch[6];
    out.TextButtonCtor = fixAddr(7); out.tbPatchSize      = fixPatch[7];
    out.TextButtonDraw = fixAddr(8); out.tbdPatchSize     = fixPatch[8];
    out.PlayMovie      = fixAddr(9); out.pmPatchSize      = fixPatch[9];
    out.VQCallBack     = fixAddr(10); out.vqPatchSize     = fixPatch[10];
    out.VQAOpen        = fixAddr(11); out.vqaOpenPatchSize = fixPatch[11];
    out.VQAPlay        = fixAddr(12); out.vqaPlayPatchSize = fixPatch[12];
    // VQPalettePtr is a data global; signature scan does not guess it.
    // Signature scan never enables the hand-verified TD map-caption layout.
    out.tdMapLayoutValid = false;
    out.profile = 7;
    out.valid = true;
    return true;
}
