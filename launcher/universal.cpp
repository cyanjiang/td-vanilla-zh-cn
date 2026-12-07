// Compiler-agnostic hook-point discovery for Vanilla-Conquer TD x64 exe.
// Implements the same rules validated by adapt_exe.py, using only PE parsing
// and lightweight byte/operand scans (no external disassembler needed).
#include "universal.h"
#include "../i18n_inject/td_signatures.h"
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
#include <cstdlib>

struct Section { uint32_t va, vsize, rawOff, rawSize; char name[8]; };

static bool ReadFileAll(const wchar_t* path, std::vector<unsigned char>& buf)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD sz = GetFileSize(f, nullptr);
    if (sz == INVALID_FILE_SIZE || sz == 0) { CloseHandle(f); return false; }
    buf.resize(sz);
    DWORD got = 0;
    BOOL ok = ReadFile(f, buf.data(), sz, &got, nullptr);
    CloseHandle(f);
    return ok && got == sz;
}

static uint32_t RvaToOff(const std::vector<Section>& secs, uint32_t rva,
                         const std::vector<unsigned char>& d)
{
    for (const auto& s : secs) {
        uint32_t span = s.vsize > s.rawSize ? s.vsize : s.rawSize;
        if (rva >= s.va && rva < s.va + span) {
            uint32_t off = s.rawOff + (rva - s.va);
            return off < d.size() ? off : 0;
        }
    }
    return 0;
}

// find a byte signature inside .data/.rdata; return file offset (0 = none)
static size_t FindDataSig(const std::vector<unsigned char>& d,
                          const std::vector<Section>& secs,
                          const unsigned char* sig, size_t sigLen)
{
    for (const auto& s : secs) {
        if (!(!strncmp(s.name, ".data", 5) || !strncmp(s.name, ".rdata", 6))) continue;
        size_t begin = s.rawOff, end = begin + s.rawSize;
        if (end > d.size()) end = d.size();
        for (size_t i = begin; i + sigLen <= end; ++i) {
            if (!memcmp(&d[i], sig, sigLen)) return i;
        }
    }
    return 0;
}

static size_t SigInText(const std::vector<unsigned char>& d,
                        const std::vector<Section>& secs,
                        const unsigned char* sig, size_t sigLen)
{
    for (const auto& s : secs) {
        if (strncmp(s.name, ".text", 5)) continue;
        size_t begin = s.rawOff, end = begin + s.rawSize;
        if (end > d.size()) end = d.size();
        for (size_t i = begin; i + sigLen <= end; ++i)
            if (!memcmp(&d[i], sig, sigLen)) return i;
    }
    return 0;
}

// Find a byte signature in .text ONLY if it matches exactly once. Zero or
// multiple matches are treated as "not found" so a hook is never placed at a
// guessed address. Returns the file offset, or 0 on ambiguity/absence.
static size_t UniqueSigInText(const std::vector<unsigned char>& d,
                              const std::vector<Section>& secs,
                              const unsigned char* sig, size_t sigLen)
{
    size_t found = 0, count = 0;
    for (const auto& s : secs) {
        if (strncmp(s.name, ".text", 5)) continue;
        size_t begin = s.rawOff, end = begin + s.rawSize;
        if (end > d.size()) end = d.size();
        for (size_t i = begin; i + sigLen <= end; ++i) {
            if (memcmp(&d[i], sig, sigLen)) continue;
            if (++count == 1) found = i;
            if (count > 1) return 0;
        }
    }
    return count == 1 ? found : 0;
}

// x86-64 instruction length decoder (sufficient for scanning function prologs
// and data xrefs; handles prefixes, REX, ModRM/SIB, immediate and displacement).
static int InsLen(const unsigned char* p, size_t avail)
{
    size_t i = 0;
    // legacy prefixes + REX
    while (i < avail) {
        unsigned char b = p[i];
        if (b == 0x66 || b == 0x67 || b == 0xf0 || b == 0xf2 || b == 0xf3 ||
            b == 0x2e || b == 0x36 || b == 0x3e || b == 0x26 || b == 0x64 || b == 0x65) { ++i; continue; }
        if ((b & 0xf0) == 0x40) { ++i; continue; } // REX
        break;
    }
    if (i >= avail) return 1;
    unsigned char op = p[i++];
    if (op == 0x0f) { // two-byte opcode
        if (i >= avail) return (int)i;
        unsigned char op2 = p[i++];
        // generic: treat 0f xx like one-byte with ModRM unless known no-ModRM
        if (op2 >= 0x80) {
            unsigned char modrm = 0;
            if (i < avail) modrm = p[i++];
            int mod = modrm >> 6, rm = modrm & 7;
            int disp = 0;
            if (mod == 1) disp = 1;
            else if (mod == 2) disp = 4;
            else if (mod == 0 && rm == 5) disp = 4;
            if (mod != 3 && rm == 4 && i < avail) { unsigned char sib = p[i++]; (void)sib; }
            return (int)(i + disp);
        }
        return (int)i;
    }
    // one-byte opcode: decide operand shape
    int modrmNeeded = 0;
    // most opcodes 0x00..0x3f, 0x50..0x5f, 0x70..0x7f, 0xb0..0xbf etc have no ModRM
    if (op <= 0x3f) modrmNeeded = 1;
    else if (op >= 0x50 && op <= 0x5f) modrmNeeded = 0;
    else if (op == 0x68 || op == 0x6a) { return (int)(i + (op == 0x68 ? 4 : 1)); }
    else if (op >= 0x70 && op <= 0x7f) { return (int)(i + 1); } // short jcc
    else if (op == 0x90 || op == 0x91 || op == 0x98 || op == 0x99) modrmNeeded = 0;
    else if (op >= 0xa0 && op <= 0xa3) { return (int)(i + 8); } // moffs64
    else if (op >= 0xa4 && op <= 0xa7) modrmNeeded = 0;
    else if (op >= 0xb0 && op <= 0xb7) { return (int)(i + 1); } // mov r8,imm8
    else if (op >= 0xb8 && op <= 0xbf) { return (int)(i + (i > 0 ? 8 : 8)); } // mov r64,imm64
    else if (op == 0xc2 || op == 0xc3 || op == 0xcc) modrmNeeded = 0;
    else modrmNeeded = 1;

    if (!modrmNeeded) return (int)i;
    if (i >= avail) return (int)i;
    unsigned char modrm = p[i++];
    int mod = modrm >> 6, rm = modrm & 7;
    int disp = 0;
    if (mod == 1) disp = 1;
    else if (mod == 2) disp = 4;
    else if (mod == 0 && rm == 5) disp = 4;
    if (mod != 3 && rm == 4 && i < avail) { // SIB
        unsigned char sib = p[i++];
        int sibBase = sib & 7;
        if (mod == 0 && sibBase == 5) disp = 4;
    }
    i += disp;
    // immediates for common opcodes
    if (op == 0x69 || op == 0x6b || op == 0xc1 || op == 0xd1 || op == 0x83 || op == 0x81)
        i += (op == 0x6b || op == 0x83 ? 1 : 4);
    return (int)i < 1 ? 1 : (int)i;
}

bool AdaptExe(const wchar_t* exePath, UniversalProfile& out)
{
    std::vector<unsigned char> d;
    if (!ReadFileAll(exePath, d) || d.size() < 0x200) return false;
    if (d[0] != 'M' || d[1] != 'Z') return false;
    uint32_t peOff = 0; memcpy(&peOff, &d[0x3c], 4);
    if (peOff + 24 > d.size()) return false;
    if (memcmp(&d[peOff], "PE\0\0", 4)) return false;
    uint16_t machine = 0; memcpy(&machine, &d[peOff+4], 2);
    if (machine != 0x8664) return false;

    uint32_t ts = 0; memcpy(&ts, &d[peOff+8], 4);
    uint16_t nsec = 0; memcpy(&nsec, &d[peOff+6], 2);
    uint16_t optsz = 0; memcpy(&optsz, &d[peOff+20], 2);
    uint32_t img = 0; memcpy(&img, &d[peOff+24+56], 4);
    uint64_t base = 0; memcpy(&base, &d[peOff+24+24], 8);

    std::vector<Section> secs;
    uint32_t so = peOff + 24 + optsz;
    for (uint16_t i = 0; i < nsec; ++i) {
        Section s = {};
        size_t o = so + (size_t)40 * i;
        if (o + 40 > d.size()) break;
        memcpy(s.name, &d[o], 8); s.name[7] = 0;
        memcpy(&s.vsize,  &d[o+8], 4);
        memcpy(&s.va,     &d[o+12], 4);
        memcpy(&s.rawSize,&d[o+16], 4);
        memcpy(&s.rawOff, &d[o+20], 4);
        secs.push_back(s);
    }

    // 1) ColorXlat signature: 00 01 02 .. 0f 01 00 00 00
    unsigned char xlatSig[20];
    for (int i = 0; i < 16; ++i) xlatSig[i] = (unsigned char)i;
    xlatSig[16] = 1; xlatSig[17] = xlatSig[18] = xlatSig[19] = 0;
    size_t xlatOff = FindDataSig(d, secs, xlatSig, sizeof(xlatSig));
    if (!xlatOff) return false;

    // derive RVA of xlat from section
    auto rvaOf = [&](size_t fileOff) -> uint32_t {
        for (const auto& s : secs)
            if (fileOff >= s.rawOff && fileOff < s.rawOff + s.rawSize)
                return s.va + (uint32_t)(fileOff - s.rawOff);
        return 0;
    };
    uint32_t xlatRva = rvaOf(xlatOff);

    // 2) FontWidth block 08 08 00 00 ...: may appear multiple times; choose
    //    the occurrence nearest ColorXlat (font globals sit together in .data).
    unsigned char fwSig[8] = {8,8,0,0,0,0,0,0};
    size_t fwOff = 0;
    for (const auto& s : secs) {
        if (!(!strncmp(s.name, ".data", 5) || !strncmp(s.name, ".rdata", 6))) continue;
        size_t begin = s.rawOff, end = begin + s.rawSize;
        if (end > d.size()) end = d.size();
        for (size_t i = begin; i + 8 <= end; ++i) {
            if (memcmp(&d[i], fwSig, 8)) continue;
            uint32_t rva = rvaOf(i);
            if (!fwOff || (int64_t)std::llabs((int64_t)rva - (int64_t)xlatRva) <
                          (int64_t)std::llabs((int64_t)rvaOf(fwOff) - (int64_t)xlatRva))
                fwOff = i;
        }
    }
    if (!fwOff) return false;
    uint32_t fwRva = rvaOf(fwOff);

    // 3) Buffer_Print: locate by prolog pattern, then disambiguate multiple
    //    matches by checking the function body references ColorXlat via RIP-
    //    relative addressing. This removes false positives (e.g. GCC's 0x1870).
    static const unsigned char bpMsvc[] = {0x48,0x89,0x4c,0x24,0x08,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x57};
    static const unsigned char bpGcc[]  = {0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x57,0x56,0x53,0x48,0x81,0xec};
    static const unsigned char bpMsvc2[]= {0x48,0x8b,0xc4,0x48,0x89,0x48,0x08,0x57,0x41,0x55,0x41,0x56,0x48,0x81,0xec};
    struct BpPat { const unsigned char* b; size_t n; int patch; };
    BpPat pats[] = {{bpMsvc,sizeof(bpMsvc),21},{bpGcc,sizeof(bpGcc),19},{bpMsvc2,sizeof(bpMsvc2),19}};

    auto bodyRefsXlat = [&](size_t startOff) -> bool {
        // scan ~0x600 bytes of instructions for a RIP-relative target inside
        // [xlatRva, xlatRva+0x110)
        size_t p = startOff, end = startOff + 0x600;
        if (end > d.size()) end = d.size();
        int steps = 0;
        while (p + 8 <= end && steps++ < 400) {
            uint32_t rva = rvaOf(p);
            // check any 4-byte little-endian disp at p+len that could target xlat.
            // Find rip-relative: modrm mod=00 rm=101 => disp32 follows; target = next off + disp
            int len = InsLen((const unsigned char*)&d[p], end - p);
            if (len < 2) { ++p; continue; }
            // heuristic: look at bytes for a modrm 0x05/0x0d pattern with disp32
            for (int k = 1; k < len && p + k + 4 <= end; ++k) {
                unsigned char modrm = d[p+k];
                int mod = modrm >> 6, rm = modrm & 7;
                if (mod == 0 && rm == 5) {
                    int32_t disp; memcpy(&disp, &d[p+k+1], 4);
                    // rva is instruction-start RVA; disp is relative to the
                    // end of the disp32 field, all in RVA space.
                    int64_t targetRva = (int64_t)rva + (k + 1 + 4) + (int64_t)disp;
                    if (targetRva >= (int64_t)xlatRva && targetRva < (int64_t)(xlatRva + 0x110)) return true;
                }
            }
            p += len;
        }
        return false;
    };

    size_t bpOff = 0; int bpPatch = 19;
    for (const auto& pt : pats) {
        for (const auto& s : secs) {
            if (strncmp(s.name, ".text", 5)) continue;
            size_t begin = s.rawOff, end = begin + s.rawSize;
            if (end > d.size()) end = d.size();
            for (size_t i = begin; i + pt.n <= end; ++i) {
                if (memcmp(&d[i], pt.b, pt.n)) continue;
                if (bodyRefsXlat(i)) { bpOff = i; bpPatch = pt.patch; break; }
            }
            if (bpOff) break;
        }
        if (bpOff) break;
    }
    // last resort: first match of MSVC/GCC pattern without xref verification
    if (!bpOff) { bpOff = SigInText(d, secs, bpMsvc, sizeof(bpMsvc)); bpPatch = 21; }
    if (!bpOff) return false;

    // 4) String_Pixel_Width: null-check + first-byte-read pattern.
    // MSVC: sub rsp,8; mov r9,rcx; test rcx,rcx ; GCC: test rcx,rcx; je; movzx eax,byte ptr[rcx]
    static const unsigned char swMsvc[] = {0x48,0x83,0xec,0x08,0x4c,0x8b,0xc9,0x48,0x85,0xc9};
    static const unsigned char swGcc[]  = {0x48,0x85,0xc9,0x74,0x5b,0x0f,0xb6,0x01,0x84,0xc0};
    // MSVC prolog has no RIP-relative op before its instruction boundary (+14):
    // use a full-length 14-byte patch, swRipDisp = -1.
    // GCC prolog has `mov r10,[rip+..]` at +12: stop there with a 12-byte jump,
    // swRipDisp = 12, patch size 19 (the built-in GCC profile uses exactly this).
    int swRipDisp = -1, swPatchSize = 14;
    size_t swOff = SigInText(d, secs, swMsvc, sizeof(swMsvc));
    if (!swOff) {
        swOff = SigInText(d, secs, swGcc, sizeof(swGcc));
        if (swOff) { swRipDisp = 12; swPatchSize = 19; }
    }

    // 5) ProgEnd: sub rsp,0x28 / test dl,dl (both compilers).
    //    ForceCD: cmp ecx,-2 ; je  (the je displacement differs by compiler,
    //    so only match the stable 4-byte prefix).
    static const unsigned char peMsvc[] = {0x48,0x83,0xec,0x28,0x84,0xd2,0x74};
    static const unsigned char peGcc[]  = {0x41,0x54,0x53,0x48,0x83,0xec,0x28,0x84,0xd2};
    static const unsigned char cdGcc[] = {0x83,0xf9,0xfe,0x74,0x21,0x48,0x8b,0x05};
    static const unsigned char cdMsvc[]= {0x40,0x53,0x48,0x83,0xec,0x20,0x8b,0xd9,0x83,0xf9,0xfe};
    // Try GCC's longer prolog first (it contains the MSVC short pattern at
    // offset +3), then MSVC's. Whichever exists identifies the true entry.
    size_t peOff2 = SigInText(d, secs, peGcc, sizeof(peGcc));
    if (!peOff2) peOff2 = SigInText(d, secs, peMsvc, sizeof(peMsvc));
    size_t cdOff = SigInText(d, secs, cdGcc, sizeof(cdGcc));
    if (!cdOff) cdOff = SigInText(d, secs, cdMsvc, sizeof(cdMsvc));

    memset(&out, 0, sizeof(out));
    out.ts = ts; out.img = img; out.imageBase = base;
    out.ColorXlat = xlatRva;
    out.FontWidth = fwRva;
    out.FontHeight = fwRva + 1;
    out.BufferPrint = rvaOf(bpOff);
    out.bpPatch = bpPatch;
    if (swOff) {
        out.StringPixelWidth = rvaOf(swOff);
        out.swPatch = swPatchSize;
        out.swRipDisp = swRipDisp;
    }
    if (peOff2) out.ProgEnd = rvaOf(peOff2);
    if (cdOff)  out.ForceCD = rvaOf(cdOff);

    // 6) True-fix hooks: discover by unique 24-byte prolog signature.
    //    Each symbol is accepted only when its signature appears exactly once
    //    in .text. Any compiler change that rewrites the prolog simply leaves
    //    the symbol at 0 (disabled), which the DLL handles safely.
    for (int i = 0; i < kTdFixSignatureCount; ++i) {
        const TdFixSignature& f = kTdFixSignatures[i];
        size_t off = UniqueSigInText(d, secs, f.sig, sizeof(f.sig));
        if (!off) continue;
        uint32_t rva = rvaOf(off);
        if (!rva) continue;
        int patch = f.patchSize;
        switch (i) {
            case 0: out.ExtractString  = rva; out.esPatch  = patch; break;
            case 1: out.CcDrawShape    = rva; out.ccPatch  = patch; break;
            case 2: out.MixRetrieve    = rva; out.mrPatch  = patch; break;
            case 3: out.HiresRetrieve  = rva; out.hrPatch  = patch; break;
            case 4: out.FrameHeight    = rva; break; // address-only
            case 5: out.ScorePrintCtor = rva; out.spPatch  = patch; break;
            case 6: out.BuildFrame     = rva; out.bfPatch  = patch; break;
            case 7: out.TextButtonCtor = rva; out.tbPatch  = patch; break;
            case 8: out.TextButtonDraw = rva; out.tbdPatch = patch; break;
            case 9: out.PlayMovie      = rva; out.pmPatch   = patch; break;
            case 10: out.VQCallBack    = rva; out.vqPatch   = patch; break;
        }
    }

    // 7) VQPalette pointer global. VQA_Flag_To_Set_Palette stores the new
    //    palette pointer with `mov [rip+disp32], rcx`, immediately followed by
    //    stores to VQNumBytes/VQSlowpal/VQPaletteChange. Resolve the RIP-relative
    //    target and accept it only when exactly one candidate lands in .data.
    {
        static const unsigned char vpSig[3] = {0x48, 0x89, 0x0d};
        uint32_t candidate = 0;
        int matches = 0;
        for (const auto& s : secs) {
            if (strncmp(s.name, ".text", 5)) continue;
            size_t begin = s.rawOff, end = begin + s.rawSize;
            if (end > d.size()) end = d.size();
            for (size_t i = begin; i + 28 <= end; ++i) {
                if (memcmp(&d[i], vpSig, 3)) continue;
                if (d[i + 7] != 0x89 || d[i + 8] != 0x15) continue;
                // VQA_Flag_To_Set_Palette also stores numbytes (dword),
                // slowpal (byte) and palette-change (byte), then returns.
                if (d[i + 13] != 0x44 || d[i + 14] != 0x88 || d[i + 15] != 0x05) continue;
                if (d[i + 20] != 0xc6 || d[i + 21] != 0x05) continue;
                if (d[i + 26] != 0x01 || d[i + 27] != 0xc3) continue;
                int32_t disp = 0; memcpy(&disp, &d[i + 3], 4);
                int64_t target = (int64_t)rvaOf(i) + 7 + disp;
                bool inData = false;
                for (const auto& ds : secs) {
                    if (strncmp(ds.name, ".data", 5)) continue;
                    if (target >= (int64_t)ds.va && target < (int64_t)(ds.va + ds.vsize)) inData = true;
                }
                if (!inData) continue;
                candidate = (uint32_t)target;
                ++matches;
            }
        }
        if (matches == 1) out.VQPalettePtr = candidate;
    }

    return out.BufferPrint && out.StringPixelWidth && out.ColorXlat;
}

// Write a profile file in the DLL's key=value format.
bool WriteProfileFile(const wchar_t* dir, const UniversalProfile& p)
{
    wchar_t path[MAX_PATH];
    // `dir` comes from LoadConfig/TrimTrailingSlash and normally has no
    // trailing separator. Always insert one so the profile lands *inside*
    // the game directory, where the DLL looks for it.
    size_t dirLen = wcslen(dir);
    if (dirLen && dir[dirLen - 1] == L'\\')
        swprintf_s(path, MAX_PATH, L"%svc_hooks_%08x_%08x.txt", dir, p.ts, p.img);
    else
        swprintf_s(path, MAX_PATH, L"%s\\vc_hooks_%08x_%08x.txt", dir, p.ts, p.img);
    FILE* f = _wfopen(path, L"w");
    if (!f) return false;
    fwprintf(f, L"# auto-generated by launcher (universal adapter)\n");
    fwprintf(f, L"# ts=%08x img=%08x\n", p.ts, p.img);
    fwprintf(f, L"ColorXlat=0x%08x\n", p.ColorXlat);
    fwprintf(f, L"FontHeight=0x%08x\n", p.FontHeight);
    fwprintf(f, L"BufferPrint=0x%08x\n", p.BufferPrint);
    fwprintf(f, L"bpPatchSize=%d\n", p.bpPatch);
    if (p.StringPixelWidth) {
        fwprintf(f, L"StringPixelWidth=0x%08x\n", p.StringPixelWidth);
        fwprintf(f, L"swPatchSize=%d\n", p.swPatch ? p.swPatch : 19);
        fwprintf(f, L"swRipDisp=%d\n", p.swRipDisp);
    }
    if (p.CharPixelWidth) fwprintf(f, L"CharPixelWidth=0x%08x\n", p.CharPixelWidth);
    if (p.ForceCD)  fwprintf(f, L"ForceCD=0x%08x\n", p.ForceCD);
    if (p.ProgEnd)  fwprintf(f, L"ProgEnd=0x%08x\n", p.ProgEnd);
    if (p.BGMessageBox) fwprintf(f, L"BGMessageBox=0x%08x\n", p.BGMessageBox);
    // True-fix hooks (signature-discovered). Written only when found, so the
    // DLL leaves them disabled when they are absent.
    if (p.ExtractString)  { fwprintf(f, L"ExtractString=0x%08x\n",  p.ExtractString);  fwprintf(f, L"esPatch=%d\n", p.esPatch); }
    if (p.CcDrawShape)    { fwprintf(f, L"CcDrawShape=0x%08x\n",    p.CcDrawShape);    fwprintf(f, L"ccPatch=%d\n", p.ccPatch); }
    if (p.MixRetrieve)    { fwprintf(f, L"MixRetrieve=0x%08x\n",    p.MixRetrieve);    fwprintf(f, L"mrPatch=%d\n", p.mrPatch); }
    if (p.HiresRetrieve)  { fwprintf(f, L"HiresRetrieve=0x%08x\n",  p.HiresRetrieve);  fwprintf(f, L"hrPatch=%d\n", p.hrPatch); }
    if (p.FrameHeight)      fwprintf(f, L"FrameHeight=0x%08x\n",      p.FrameHeight);
    if (p.ScorePrintCtor) { fwprintf(f, L"ScorePrintCtor=0x%08x\n", p.ScorePrintCtor); fwprintf(f, L"spPatch=%d\n", p.spPatch); }
    if (p.BuildFrame)     { fwprintf(f, L"BuildFrame=0x%08x\n",     p.BuildFrame);     fwprintf(f, L"bfPatch=%d\n", p.bfPatch); }
    if (p.TextButtonCtor) { fwprintf(f, L"TextButtonCtor=0x%08x\n", p.TextButtonCtor); fwprintf(f, L"tbPatch=%d\n", p.tbPatch); }
    if (p.TextButtonDraw) { fwprintf(f, L"TextButtonDraw=0x%08x\n", p.TextButtonDraw); fwprintf(f, L"tbdPatch=%d\n", p.tbdPatch); }
    if (p.PlayMovie)      { fwprintf(f, L"PlayMovie=0x%08x\n",      p.PlayMovie);      fwprintf(f, L"pmPatch=%d\n", p.pmPatch); }
    if (p.VQCallBack)     { fwprintf(f, L"VQCallBack=0x%08x\n",     p.VQCallBack);     fwprintf(f, L"vqPatch=%d\n", p.vqPatch); }
    if (p.VQPalettePtr)    fwprintf(f, L"VQPalettePtr=0x%08x\n",    p.VQPalettePtr);
    fclose(f);
    return true;
}
