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
    uint64_t fmt = 0; int fmtPatch = 0;
    int bpPatch = 19, swPatch = 19, cwPatch = 0, bgPatch = 0;
    // True-fix hooks from the launcher's universal profile file.
    uint64_t es = 0, mr = 0, hr = 0, sp = 0, bf = 0;
    uint64_t ib = 0; int ibPatch = 0;
    uint64_t pm = 0, vq = 0, vqpal = 0, vqaOpen = 0, vqaPlay = 0;
    int esPatch = 0, mrPatch = 0, hrPatch = 0;
    int spPatch = 0, bfPatch = 0;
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
        else if (!strcmp(p, "FormatWindowString")) { fmt = v; }
        else if (!strcmp(p, "fmtPatch"))       { fmtPatch = (int)v; }
        else if (!strcmp(p, "ForceCD"))     { cd = v; }
        else if (!strcmp(p, "ProgEnd"))     { pe = v; }
        else if (!strcmp(p, "BGMessageBox")){ bg = v; }
        else if (!strcmp(p, "bgPatchSize")) { bgPatch = (int)v; }
        else if (!strcmp(p, "IniBrief"))    { ib = v; }
        else if (!strcmp(p, "ibPatch"))     { ibPatch = (int)v; }
        else if (!strcmp(p, "ExtractString")) { es = v; }
        else if (!strcmp(p, "esPatch"))       { esPatch = (int)v; }
        else if (!strcmp(p, "MixRetrieve"))   { mr = v; }
        else if (!strcmp(p, "mrPatch"))       { mrPatch = (int)v; }
        else if (!strcmp(p, "HiresRetrieve")) { hr = v; }
        else if (!strcmp(p, "hrPatch"))       { hrPatch = (int)v; }
        else if (!strcmp(p, "ScorePrintCtor")){ sp = v; }
        else if (!strcmp(p, "spPatch"))       { spPatch = (int)v; }
        else if (!strcmp(p, "BuildFrame"))    { bf = v; }
        else if (!strcmp(p, "bfPatch"))       { bfPatch = (int)v; }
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
    out.FormatWindowString = fmt ? moduleBase + fmt : 0;
    out.fmtPatchSize = fmtPatch >= 14 ? fmtPatch : 0;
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
    out.MixRetrieve     = mr  ? moduleBase + mr  : 0;  out.mrPatchSize      = mrPatch;
    out.HiresRetrieve   = hr  ? moduleBase + hr  : 0;  out.hrPatchSize      = hrPatch;
    out.ScorePrintCtor  = sp  ? moduleBase + sp  : 0;  out.spPatchSize      = spPatch;
    out.BuildFrame      = bf  ? moduleBase + bf  : 0;  out.bfPatchSize      = bfPatch;
    out.PlayMovie       = pm  ? moduleBase + pm  : 0;  out.pmPatchSize      = pmPatch;
    out.VQCallBack      = vq  ? moduleBase + vq  : 0;  out.vqPatchSize      = vqPatch;
    out.VQPalettePtr    = vqpal ? moduleBase + vqpal : 0;
    out.VQAOpen         = vqaOpen ? moduleBase + vqaOpen : 0;  out.vqaOpenPatchSize = vqaOpenPatch;
    out.VQAPlay         = vqaPlay ? moduleBase + vqaPlay : 0;  out.vqaPlayPatchSize = vqaPlayPatch;
    out.profile = 8; // external profile file
    // External profiles never carry the hand-verified TD map-caption layout.
    out.valid = true;
    return true;
}

// ---------------------------------------------------------------------------
// Byte-signature fallback. All hook addresses are derived from the exe's own
// bytes (function prologs / data signatures / call graphs); no build-specific
// RVA table exists in this injector. The launcher's static scanner writes the
// complete, compiler-agnostic profile that is preferred above these patterns.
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

    // 1) external universal profile FIRST. The launcher statically scans the
    //    current exe and writes vc_hooks_<ts>_<img>.txt with every hook it can
    //    locate (including briefings, VQ palette and the FMV hooks). This is
    //    the only source that carries the full symbol set, so it must win over
    //    the generic signature scan below. No fixed address is involved: every
    //    value is derived from the exe's own bytes at launch time.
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
    // Format_Window_String prologs (both verified unique in their exe).
    // True function entry 0x392b0 (21B, unique). Old 14B sig began at 0x392c0,
    // the 2nd byte of `sub rsp,0x20`; calling it without REX.W zeroed rsp hi32.
    static const uint8_t fmtMsvc[] = {0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18,0x56,0x41,0x56,0x41,0x57,0x48,0x83,0xec,0x20,0x33,0xed};
    static const uint8_t fmtGcc[]  = {0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x57,0x56,0x53,0x48,0x83,0xec,0x28,0x41,0xc7,0x00,0x00};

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
    uint64_t fmtRva = 0; int fmtPatch = 0;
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
            if (!fmtRva) {
                uint64_t off = ScanUnique(s, n, fmtMsvc, sizeof(fmtMsvc));
                if (off != UINT64_MAX) { fmtRva = sec->VirtualAddress + off; fmtPatch = 19; }
                else {
                    off = ScanUnique(s, n, fmtGcc, sizeof(fmtGcc));
                    if (off != UINT64_MAX) { fmtRva = sec->VirtualAddress + off; fmtPatch = 16; }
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
    out.FormatWindowString = fmtRva ? moduleBase + fmtRva : 0;
    out.fmtPatchSize = fmtPatch;
    out.swPatchSize = swPatch;
    out.swRipDispOffset = swRip;
    // Signature-discovered true-fix hooks (0 = disabled). Map indices to the
    // kTdFixSignatures order: 0 es,1 mr,2 hr,3 sp,4 bf,
    // 5 PlayMovie,6 VQCallBack,7 VQAOpen,8 VQAPlay.
    auto fixAddr = [&](int k) -> uint64_t { return fixRva[k] ? moduleBase + fixRva[k] : 0; };
    out.ExtractString  = fixAddr(0); out.extractPatchSize = fixPatch[0];
out.MixRetrieve    = fixAddr(1); out.mrPatchSize      = fixPatch[1];
out.HiresRetrieve  = fixAddr(2); out.hrPatchSize      = fixPatch[2];
out.ScorePrintCtor = fixAddr(3); out.spPatchSize      = fixPatch[3];
out.BuildFrame     = fixAddr(4); out.bfPatchSize      = fixPatch[4];
out.PlayMovie      = fixAddr(5); out.pmPatchSize      = fixPatch[5];
out.VQCallBack     = fixAddr(6); out.vqPatchSize     = fixPatch[6];
out.VQAOpen        = fixAddr(7); out.vqaOpenPatchSize = fixPatch[7];
out.VQAPlay        = fixAddr(8); out.vqaPlayPatchSize = fixPatch[8];
    // VQPalettePtr is a data global; signature scan does not guess it.
    // Signature scan never enables the hand-verified TD map-caption layout.
    out.profile = 7;
    out.valid = true;
    return true;
}
