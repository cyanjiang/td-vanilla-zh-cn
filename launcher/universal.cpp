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

// --- Compiler-agnostic VQA_Play locator (source-level constants) -----------
// VQA_Play contains the fps division `idiv [handle+0x54]` with a sibling
// `imul ..., 0x3c`. The `idiv [reg+0x54]` is UNIQUE in .text on both MSVC and
// MinGW builds. We find it by byte pattern, then attribute it to the enclosing
// function using the set of E8 rel32 call targets (function entries), which
// never depends on prologue bytes. Caller count is a soft check (MSVC=3,
// GCC=2 because GCC folds the GDI/NOD branches).
struct VqaPlayLoc { uint32_t rva; int patchSize; };

static bool LocateVqaPlayUniversal(const std::vector<unsigned char>& d,
                                   const std::vector<Section>& secs,
                                   VqaPlayLoc& outLoc)
{
    // helper: .text raw range
    const Section* text = nullptr;
    for (const auto& s : secs) if (!strncmp(s.name, ".text", 5)) { text = &s; break; }
    if (!text) return false;
    size_t begin = text->rawOff;
    size_t end = begin + text->rawSize;
    if (end > d.size()) end = d.size();
    auto rvaOf = [&](size_t off) -> uint32_t {
        for (const auto& s : secs)
            if (off >= s.rawOff && off < s.rawOff + s.rawSize)
                return s.va + (uint32_t)(off - s.rawOff);
        return 0;
    };

    // 1) find idiv [reg+disp8=0x54]: F7 /7 with mod=01 disp8=0x54.
    //    forms: F7 7C 24 54 (no REX, [rsp+0x54]) or 41 F7 7C 24 54 ([r12+0x54])
    //    Generalize: [REX] F7 modrm(0x7c|0x74) [SIB] 0x54 ; reg may vary -> modrm&0x38==0x38
    // Dedupe by the actual F7 opcode offset (p), not the scan start (i):
    // a REX-prefixed `41 F7 7C 24 54` matches once at i=REX and once at
    // i=F7 (REX skipped), which would otherwise look like 2 hits.
    std::vector<size_t> idivOffs;
    for (size_t i = begin; i + 6 <= end; ++i) {
        size_t p = i;
        if ((d[p] & 0xf0) == 0x40) ++p;              // optional REX
        if (p + 3 >= end || d[p] != 0xF7) continue;
        unsigned char modrm = d[p+1];
        if ((modrm & 0x38) != 0x38) continue;         // /7 (idiv)
        int mod = modrm >> 6, rm = modrm & 7;
        size_t q = p + 2;
        if (mod == 1 && rm == 4) { q = p + 3; if (q >= end) continue; } // SIB
        if (mod == 1 && q < end && d[q] == 0x54) {
            bool seen = false;
            for (size_t prev : idivOffs) if (prev == p) { seen = true; break; }
            if (!seen) idivOffs.push_back(p);
        }
    }
    if (idivOffs.size() != 1) return false;          // ambiguity -> disable
    uint32_t idivRva = rvaOf(idivOffs[0]);

    // 2) collect function entries from E8 rel32 call targets
    std::vector<uint32_t> entries;
    std::vector<uint32_t> callers;
    for (size_t i = begin; i + 5 <= end; ++i) {
        if (d[i] != 0xE8) continue;
        int32_t rel; memcpy(&rel, &d[i+1], 4);
        int64_t tgt = (int64_t)rvaOf(i) + 5 + rel;
        if (tgt >= text->va && tgt < (int64_t)text->va + text->vsize) {
            entries.push_back((uint32_t)tgt);
            callers.push_back(rvaOf(i));
        }
    }
    uint32_t entry = 0;
    for (uint32_t e : entries) if (e <= idivRva && e > entry) entry = e;
    if (!entry) return false;

    // 3) count callers of `entry` (soft check: >= 2)
    int nc = 0;
    for (size_t i = begin; i + 5 <= end; ++i) {
        if (d[i] != 0xE8) continue;
        int32_t rel; memcpy(&rel, &d[i+1], 4);
        if ((int64_t)rvaOf(i) + 5 + rel == entry) ++nc;
    }
    if (nc < 2) return false;

    // 4) verify sibling `imul ..., 0x3c` between entry and idivRva+0x40:
    //    imul r32, r/m32, imm8 = 6B /r [disp8] 3C. The imm8 lands at +1..+3
    //    depending on ModRM/disp (MSVC: 6B C0 3C; GCC: 6B 40 24 3C).
    uint32_t lo = entry, hi = idivRva + 0x40;
    bool imulOk = false;
    for (size_t i = begin; i + 4 <= end; ++i) {
        uint32_t rva = rvaOf(i);
        if (rva < lo || rva > hi) continue;
        if (d[i] == 0x6B && (d[i+1] == 0x3C || d[i+2] == 0x3C || d[i+3] == 0x3C)) {
            imulOk = true; break;
        }
    }
    if (!imulOk) return false;

    // 5) patch size = instruction-boundary length >= 14, from entry.
    size_t off = RvaToOff(secs, entry, d);
    if (!off) return false;
    int patch = 0, steps = 0;
    while (patch < 14 && steps++ < 12 && (size_t)(off + patch) < end) {
        int len = InsLen((const unsigned char*)&d[off + patch], end - off - patch);
        if (len < 1) return false;
        patch += len;
    }
    if (patch < 14) return false;

    outLoc.rva = entry;
    outLoc.patchSize = patch;
    return true;
}

// --- Compiler-agnostic VQA_Open locator (source-level magic constant) ------
// VQA_Open validates the VQA file header against the "WVQA" magic 0x41515657:
//   cmp dword [rsp+disp8], 0x41515657   -> 81 7C 24 ?? 57 56 51 41
// This compares a source constant and is UNIQUE in .text on both MSVC and GCC
// builds (disp8 differs: MSVC 0x78, GCC 0x28). Attribute to enclosing function
// via call-graph entries; derive patch size at an instruction boundary.
static bool LocateVqaOpenUniversal(const std::vector<unsigned char>& d,
                                   const std::vector<Section>& secs,
                                   uint32_t& outRva, int& outPatch)
{
    const Section* text = nullptr;
    for (const auto& s : secs) if (!strncmp(s.name, ".text", 5)) { text = &s; break; }
    if (!text) return false;
    size_t begin = text->rawOff, end = begin + text->rawSize;
    if (end > d.size()) end = d.size();
    auto rvaOf = [&](size_t off) -> uint32_t {
        for (const auto& s : secs)
            if (off >= s.rawOff && off < s.rawOff + s.rawSize)
                return s.va + (uint32_t)(off - s.rawOff);
        return 0;
    };

    // 1) unique `cmp dword [rsp+disp8], 0x41515657` = 81 7C 24 ?? 57 56 51 41
    std::vector<size_t> hits;
    for (size_t i = begin; i + 8 <= end; ++i) {
        if (d[i]!=0x81 || d[i+1]!=0x7C || d[i+2]!=0x24) continue;
        if (d[i+4]==0x57 && d[i+5]==0x56 && d[i+6]==0x51 && d[i+7]==0x41)
            hits.push_back(i);
    }
    if (hits.size() != 1) return false;
    uint32_t cmpRva = rvaOf(hits[0]);

    // 2) function entries from E8 rel32, enclosing function = max entry <= cmp
    uint32_t entry = 0;
    for (size_t i = begin; i + 5 <= end; ++i) {
        if (d[i] != 0xE8) continue;
        int32_t rel; memcpy(&rel, &d[i+1], 4);
        int64_t tgt = (int64_t)rvaOf(i) + 5 + rel;
        if (tgt >= text->va && tgt < (int64_t)text->va + text->vsize &&
            (uint32_t)tgt <= cmpRva && (uint32_t)tgt > entry)
            entry = (uint32_t)tgt;
    }
    if (!entry) return false;

    // 3) cross-check: same function also has `cmp ..., 0x4d524f46` (FORM magic)
    bool formOk = false;
    for (size_t i = begin; i + 8 <= end; ++i) {
        uint32_t rva = rvaOf(i);
        if (rva < entry || rva > cmpRva + 0x40) continue;
        if (d[i]==0x81 && d[i+1]==0x7C && d[i+2]==0x24 &&
            d[i+4]==0x46 && d[i+5]==0x4F && d[i+6]==0x52 && d[i+7]==0x4D) {
            formOk = true; break;
        }
    }
    if (!formOk) return false;

    // 4) patch size at instruction boundary >= 14
    size_t off = RvaToOff(secs, entry, d);
    if (!off) return false;
    int patch = 0, steps = 0;
    while (patch < 14 && steps++ < 12 && (size_t)(off + patch) < end) {
        int len = InsLen((const unsigned char*)&d[off + patch], end - off - patch);
        if (len < 1) return false;
        patch += len;
    }
    if (patch < 14) return false;

    outRva = entry; outPatch = patch;
    return true;
}

// --- Compiler-agnostic Extract_String locator (source-level constant) ------
// Extract_String(data, id) is the single largest source of untranslated UI
// text: unit/building names, buttons, score captions all arrive by string id.
// Its signature table entry is an MSVC-only prolog, so GCC builds lost it.
// The function has two compiler-stable anchors from the C++ source:
//   * null/range guard:  test rcx,rcx ; je ; test edx,edx ; js
//   * the "string >= 4567" InternetTxt branch. MSVC emits
//     `cmp edx, 4567` (81 fa d7 11 ..), GCC emits `cmp edx, 4566`
//     (81 fa d6 11 ..) followed by `sub edx, 4567` (81 ea d7 11 ..).
// Match the guard with the low immediate byte masked, require uniqueness, and
// derive the detour length at an instruction boundary. Verified: this hits
// MSVC 0xc3590 and GCC 0xd4b20 exactly.
static bool LocateExtractStringUniversal(const std::vector<unsigned char>& d,
                                         const std::vector<Section>& secs,
                                         uint32_t& outRva, int& outPatch)
{
    const Section* text = nullptr;
    for (const auto& s : secs) if (!strncmp(s.name, ".text", 5)) { text = &s; break; }
    if (!text) return false;
    size_t begin = text->rawOff, end = begin + text->rawSize;
    if (end > d.size()) end = d.size();
    auto rvaOf = [&](size_t off) -> uint32_t {
        for (const auto& s : secs)
            if (off >= s.rawOff && off < s.rawOff + s.rawSize)
                return s.va + (uint32_t)(off - s.rawOff);
        return 0;
    };

    // test rcx,rcx / je ?? / test edx,edx / js ?? / 81 fa/d? 11 00 00
    // mask byte 4 (je disp), 8 (js disp) and 11 (d6 vs d7 immediate).
    static const unsigned char pat[] = {
        0x48,0x85,0xc9,0x74,0x00,0x85,0xd2,0x78,0x00,0x81,0xfa,0x00,0x11,0x00,0x00 };
    static const unsigned char mask[] = {
        1,1,1,1,0,1,1,1,0,1,1,0,1,1,1 };
    const int n = sizeof(pat);
    size_t found = 0, count = 0;
    for (size_t i = begin; i + n <= end; ++i) {
        bool ok = true;
        for (int k = 0; k < n; ++k) {
            if (mask[k] && d[i + k] != pat[k]) { ok = false; break; }
        }
        if (!ok) continue;
        // immediate low byte must be the 4566/4567 pair
        if (d[i + 11] != 0xd6 && d[i + 11] != 0xd7) continue;
        if (++count == 1) found = i;
        if (count > 1) return false;
    }
    if (count != 1) return false;
    uint32_t rva = rvaOf(found);

    // verify the source constant 0x11d7 appears inside this function body
    // (MSVC: cmp edx,4567; GCC: sub edx,4567).
    bool constantOk = false;
    for (size_t i = found; i + 6 <= end && i - found < 0x80; ++i) {
        if (d[i] == 0x81 && (d[i+1] == 0xea || d[i+1] == 0xfa) &&
            d[i+2] == 0xd7 && d[i+3] == 0x11 && d[i+4] == 0 && d[i+5] == 0) {
            constantOk = true; break;
        }
    }
    if (!constantOk) return false;

    // patch length at an instruction boundary, >= 14, stop before any
    // RIP-relative operand (none in this prolog).
    int patch = 0, steps = 0;
    while (patch < 14 && steps++ < 12 && (size_t)(found + patch) < end) {
        int len = InsLen((const unsigned char*)&d[found + patch], end - found - patch);
        if (len < 1) return false;
        patch += len;
    }
    if (patch < 14) return false;

    outRva = rva; outPatch = patch;
    return true;
}

// --- Compiler-agnostic Hires_Retrieve locator ------------------------------
// The 640x400 sidebar loads its three command plates with literal filenames
// "REPAIR.SHP" / "SELL.SHP" / "MAP.SHP", all embedded in the exe's .rdata.
// The code that installs those buttons passes each literal to Hires_Retrieve
// with `lea rcx,[rip+disp32]` followed shortly by `call rel32`. Both the
// string literals and the call graph survive compiler changes, so this finds
// the retrieve function on MSVC and MinGW builds without any prologue bytes.
static bool LocateHiresRetrieveUniversal(const std::vector<unsigned char>& d,
                                         const std::vector<Section>& secs,
                                         uint32_t& outRva, int& outPatch)
{
    static const char* names[] = { "REPAIR.SHP", "SELL.SHP", "MAP.SHP" };
    const Section* text = nullptr;
    for (const auto& s : secs) if (!strncmp(s.name, ".text", 5)) { text = &s; break; }
    if (!text) return false;

    uint32_t votes[3] = { 0, 0, 0 };
    auto rvaOf = [&](size_t fileOff) -> uint32_t {
        for (const auto& s : secs)
            if (fileOff >= s.rawOff && fileOff < s.rawOff + s.rawSize)
                return s.va + (uint32_t)(fileOff - s.rawOff);
        return 0;
    };

    for (int k = 0; k < 3; ++k) {
        char pat[16];
        _snprintf_s(pat, sizeof(pat), _TRUNCATE, "%s", names[k]);
        size_t len = strlen(pat);
        size_t off = FindDataSig(d, secs, (const unsigned char*)pat, len);
        if (!off) continue;
        uint32_t strRva = rvaOf(off);
        if (!strRva) continue;
        size_t begin = text->rawOff, end = begin + text->rawSize;
        if (end > d.size()) end = d.size();
        for (size_t i = begin; i + 7 <= end; ++i) {
            // lea rcx,[rip+disp32] = 48 8d 0d disp32
            if (d[i] != 0x48 || d[i+1] != 0x8d || d[i+2] != 0x0d) continue;
            int32_t disp;
            memcpy(&disp, &d[i+3], 4);
            uint32_t insRva = rvaOf(i);
            if (insRva + 7 + (int64_t)disp != strRva) continue;
            // The call follows within 32 bytes on both compilers.
            for (size_t j = i + 7; j + 5 <= end && j <= i + 40; ++j) {
                if (d[j] != 0xe8) continue;
                int32_t rel;
                memcpy(&rel, &d[j+1], 4);
                uint32_t target = rvaOf(j) + 5 + (int64_t)rel;
                if (target >= text->va && target < text->va + text->vsize) {
                    votes[k] = target;
                    break;
                }
            }
            break;
        }
    }
    // Require at least two of the three buttons to agree on the same callee.
    uint32_t best = 0; int count = 0;
    for (int k = 0; k < 3; ++k) {
        if (!votes[k]) continue;
        int n = 0;
        for (int m = 0; m < 3; ++m) if (votes[m] == votes[k]) ++n;
        if (n > count) { count = n; best = votes[k]; }
    }
    if (count < 2 || !best) return false;

    size_t off = RvaToOff(secs, best, d);
    if (!off) return false;
    int patch = 0, steps = 0;
    while (patch < 14 && steps++ < 12 && off + (size_t)patch < d.size()) {
        int len = InsLen(&d[off + patch], d.size() - off - patch);
        if (len < 1) return false;
        patch += len;
    }
    if (patch < 14) return false;
    outRva = best;
    outPatch = patch;
    return true;
}

// --- Compiler-agnostic Briefing text-block reader locator -----------------
// Mission briefings are read as a whole text block from MISSION.INI with
// INIClass::Get_TextBlock(ini, "Briefing", buffer, 512). The literal "Briefing"
// lives in .rdata and the caller reaches it with `lea rdx,[rip+disp32]` followed
// by `call rel32`. Both survive compiler changes, so this finds the reader on
// MSVC and MinGW builds without any prologue bytes. Hooking there lets us
// translate the entire briefing before the byte-wise typewriter sees it.
static bool LocateBriefingReaderUniversal(const std::vector<unsigned char>& d,
                                          const std::vector<Section>& secs,
                                          uint32_t& outRva, int& outPatch)
{
    const Section* text = nullptr;
    for (const auto& s : secs) if (!strncmp(s.name, ".text", 5)) { text = &s; break; }
    if (!text) return false;
    auto rvaOf = [&](size_t off) -> uint32_t {
        for (const auto& s : secs)
            if (off >= s.rawOff && off < s.rawOff + s.rawSize)
                return s.va + (uint32_t)(off - s.rawOff);
        return 0;
    };

    // Find "Briefing\0" in read-only data. There may be several occurrences
    // ("Briefing" section key, "GDI Briefings" heading, ...); collect them all.
    static const unsigned char key[] = { 'B','r','i','e','f','i','n','g',0 };
    std::vector<uint32_t> keyRvas;
    for (size_t off = 0; off + sizeof(key) <= d.size(); ++off) {
        if (memcmp(&d[off], key, sizeof(key))) continue;
        uint32_t r = rvaOf(off);
        if (r) keyRvas.push_back(r);
    }
    if (keyRvas.empty()) return false;

    size_t begin = text->rawOff, end = begin + text->rawSize;
    if (end > d.size()) end = d.size();
    std::vector<uint32_t> targets;
    for (uint32_t kr : keyRvas) {
        for (size_t i = begin; i + 7 <= end; ++i) {
            // lea rdx,[rip+disp32] = 48 8d 15 disp32
            if (d[i] != 0x48 || d[i+1] != 0x8d || d[i+2] != 0x15) continue;
            int32_t disp;
            memcpy(&disp, &d[i+3], 4);
            if ((int64_t)rvaOf(i) + 7 + disp != (int64_t)kr) continue;
            // Get_TextBlock is called within a few instructions after the lea.
            for (size_t j = i + 7; j + 5 <= end && j <= i + 48; ++j) {
                if (d[j] != 0xe8) continue;
                int32_t rel;
                memcpy(&rel, &d[j+1], 4);
                uint32_t target = rvaOf(j) + 5 + (int64_t)rel;
                if (target >= text->va && target < text->va + text->vsize)
                    targets.push_back(target);
                break;
            }
        }
    }
    // Require at least one call and a single distinct callee (two call sites
    // in Read_Mission_File both hit Get_TextBlock).
    uint32_t best = 0; int distinct = 0;
    for (size_t i = 0; i < targets.size(); ++i) {
        bool dup = false;
        for (size_t j = 0; j < i; ++j) if (targets[j] == targets[i]) { dup = true; break; }
        if (!dup) { ++distinct; best = targets[i]; }
    }
    if (targets.empty() || distinct != 1) return false;

    size_t off = RvaToOff(secs, best, d);
    if (!off) return false;
    int patch = 0, steps = 0;
    while (patch < 14 && steps++ < 12 && off + (size_t)patch < d.size()) {
        int len = InsLen(&d[off + patch], d.size() - off - patch);
        if (len < 1) return false;
        patch += len;
    }
    if (patch < 14) return false;
    outRva = best;
    outPatch = patch;
    return true;
}

// --- Compiler-agnostic Build_Frame locator (MinGW/GCC builds) -------------
// The sidebar Repair/Sell/Map buttons are baked-English SHP plates. The MSVC
// prolog signature in kTdFixSignatures never matches GCC, so without this the
// DLL falls back to RewriteButtonInPlace, which collapses every keyframe onto
// one payload: the pressed state loses its dark bevel and looks identical to
// the raised state. Hooking Build_Frame instead lets the DLL repaint each
// freshly decompressed frame in place, preserving every state's native bevel.
//
// GCC Build_Frame prolog (verified unique, RVA 0xdfa20 in vanillatd.exe.gcc):
//   41 57 41 56 41 55 41 54 55 57 56 53 48 83 ec 58 c7 05 ...
//   8 pushes + `sub rsp,0x58` = 16 bytes (an instruction boundary); the next
//   instruction `mov dword [rip+disp32],0` is RIP-relative and must NOT be cut.
// 18 bytes already match exactly once in .text; use that for safety.
// Semantic guard: within the first ~0x180 bytes there must be `shl reg,3`
// (framenumber << 3) and a word read of the frame header at [reg+8] (height).
static bool LocateBuildFrameUniversal(const std::vector<unsigned char>& d,
                                      const std::vector<Section>& secs,
                                      uint32_t& outRva, int& outPatch)
{
    static const unsigned char prolog[] = {
        0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,
        0x55,0x57,0x56,0x53,0x48,0x83,0xec,0x58,0xc7,0x05
    };
    const Section* text = nullptr;
    for (const auto& s : secs) if (!strncmp(s.name, ".text", 5)) { text = &s; break; }
    if (!text) return false;

    size_t begin = text->rawOff, end = begin + text->rawSize;
    if (end > d.size()) end = d.size();
    size_t hit = 0; int count = 0;
    for (size_t i = begin; i + sizeof(prolog) <= end; ++i) {
        if (memcmp(&d[i], prolog, sizeof(prolog))) continue;
        if (++count == 1) hit = i;
        if (count > 1) return false;   // must be unique
    }
    if (count != 1) return false;

    // Semantic guard: `shl r/m64,3` (REX.W 48/49 C1 /4 03) and a word read
    // of [reg+8] within the first 0x180 bytes (framenumber<<3 + header height).
    size_t limit = hit + 0x180; if (limit > end) limit = end;
    bool shl3 = false, hdr8 = false;
    for (size_t i = hit; i + 4 <= limit; ++i) {
        if ((d[i] == 0x48 || d[i] == 0x49) && d[i+1] == 0xc1 &&
            (d[i+2] & 0xf8) == 0xe0 && d[i+3] == 0x03) { shl3 = true; }
        if (d[i] == 0x0f && d[i+1] == 0xb7 && (d[i+2] & 0xc0) == 0x40 &&
            d[i+3] == 0x08) { hdr8 = true; }
        if (shl3 && hdr8) break;
    }
    if (!shl3 || !hdr8) return false;

    uint32_t rva = 0;
    for (const auto& s : secs)
        if (hit >= s.rawOff && hit < s.rawOff + s.rawSize)
            { rva = s.va + (uint32_t)(hit - s.rawOff); break; }
    if (!rva) return false;
    outRva = rva;
    outPatch = 16;   // 8 pushes + sub rsp,0x58, at an instruction boundary
    return true;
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
    // 4b) Format_Window_String: the function that sizes every WWMessageBox
    //     (including the mission briefing) and rewrites it in place with '\r'.
    //     Its byte-wise width accumulation plus unbounded backtrack is the
    //     root cause of the narrow/collapsed Chinese briefing window and the
    //     NOD#2 hang. Hooking the entry lets us wrap by codepoint and compute
    //     the window ourselves. Two compiler prologs; both signatures verified
    //     unique in their respective exe. Patch boundary is an instruction
    //     edge (MSVC 14B, GCC 16B) observed by disassembly.
    {
        // MSVC: 48 89 5c 24 10 48 89 6c 24 18 56 41 56 41 57 48 83 ec 20 33 ed
        //       (21B, unique). MUST start at the true function entry (0x392b0).
        //       The old 14B signature started at 0x392c0 -- the 2nd byte of
        //       `sub rsp,0x20` -- so CallOriginal executed `sub esp,0x20`
        //       without REX.W, zeroing rsp's high 32 bits and faulting at +0x2b.
        static const unsigned char fmtMsvc[] = {
            0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18,
            0x56,0x41,0x56,0x41,0x57,0x48,0x83,0xec,0x20,0x33,0xed};
        // GCC : 41 57 41 56 41 55 41 54 55 57 56 53 48 83 ec 28 41 c7 00 00
        //       (18B needed for uniqueness; the 16B prolog alone matches 38x)
        static const unsigned char fmtGcc[] = {
            0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x57,0x56,0x53,
            0x48,0x83,0xec,0x28,0x41,0xc7,0x00,0x00};
        size_t fo = UniqueSigInText(d, secs, fmtMsvc, sizeof(fmtMsvc));
        int fpatch = 19; // cover 2 movs + 3 pushes + `sub rsp,0x20` (ends 0x392c3)
        if (!fo) {
            fo = UniqueSigInText(d, secs, fmtGcc, sizeof(fmtGcc));
            fpatch = 16;
        }
        if (fo) {
            out.FormatWindowString = rvaOf(fo);
            out.fmtPatch = fpatch;
        }
    }
    if (peOff2) out.ProgEnd = rvaOf(peOff2);
    if (cdOff)  out.ForceCD = rvaOf(cdOff);

    // 6) True-fix hooks: discover by unique 24-byte prolog signature.
    //    Each symbol is accepted only when its signature appears exactly once
    //    in .text. Any compiler change that rewrites the prolog simply leaves
    //    the symbol at 0 (disabled), which the DLL handles safely.
    for (int i = 0; i < kTdFixSignatureCount; ++i) {
        const TdFixSignature& f = kTdFixSignatures[i];
        size_t off = UniqueSigInText(d, secs, f.sig, f.sigLen);
        if (!off) continue;
        uint32_t rva = rvaOf(off);
        if (!rva) continue;
        int patch = f.patchSize;
        switch (i) {
            case 0: out.ExtractString  = rva; out.esPatch  = patch; break;
case 1: out.MixRetrieve    = rva; out.mrPatch  = patch; break;
case 2: out.HiresRetrieve  = rva; out.hrPatch  = patch; break;
case 3: out.ScorePrintCtor = rva; out.spPatch  = patch; break;
case 4: out.BuildFrame     = rva; out.bfPatch  = patch; break;
case 5: out.PlayMovie      = rva; out.pmPatch   = patch; break;
case 6: out.VQCallBack     = rva; out.vqPatch   = patch; break;
case 7: out.VQAOpen        = rva; out.vqaOpenPatch = patch; break;
case 8: out.VQAPlay        = rva; out.vqaPlayPatch = patch; break;
        }
    }

    // 6b) Compiler-agnostic VQA_Play: source-constant locator. Overrides the
    //     prolog-signature result when found; on GCC (where MSVC prologs never
    //     match) this is the only path that recovers the FMV subtitle hook.
    {
        VqaPlayLoc loc = {};
        if (LocateVqaPlayUniversal(d, secs, loc)) {
            out.VQAPlay = loc.rva;
            out.vqaPlayPatch = loc.patchSize;
        }
    }
    // 6c) Compiler-agnostic VQA_Open: source-magic locator. Overrides the
    //     prolog-signature result when found. On GCC the WVQA/FORM header
    //     checks are the only stable anchor for this hook.
    {
        uint32_t rva = 0; int patch = 0;
        if (LocateVqaOpenUniversal(d, secs, rva, patch)) {
            out.VQAOpen = rva;
            out.vqaOpenPatch = patch;
        }
    }
    // 6c2) Compiler-agnostic Build_Frame: on GCC the MSVC prolog signature
    //      never matches, leaving BuildFrame=0 and forcing the lossy
    //      RewriteButtonInPlace fallback (pressed state looks raised). Recover
    //      the GCC function by its unique prolog + semantic guard. The MSVC
    //      signature result is kept when present.
    if (!out.BuildFrame) {
        uint32_t bfRva = 0; int bfPatch = 0;
        if (LocateBuildFrameUniversal(d, secs, bfRva, bfPatch)) {
            out.BuildFrame = bfRva;
            out.bfPatch = bfPatch;
        }
    }

    // 6d) Compiler-agnostic Extract_String: id-based UI translation. The
    //     MSVC prolog signature in kTdFixSignatures never matches GCC, so on
    //     GCC builds the position-independent source-constant locator is the
    //     only way to recover this hook.
    {
        uint32_t esRva = 0; int esPatch = 0;
        if (LocateExtractStringUniversal(d, secs, esRva, esPatch)) {
            out.ExtractString = esRva;
            out.esPatch = esPatch;
        }
    }

    // 6e) Hires_Retrieve: literal sidebar SHP filenames + call graph. This is
    //     the only hook that can capture the bitmap pointers of the three
    //     baked-English command buttons (Repair/Sell/Map) on GCC builds.
    {
        uint32_t hrRva = 0; int hrPatch = 0;
        if (LocateHiresRetrieveUniversal(d, secs, hrRva, hrPatch)) {
            out.HiresRetrieve = hrRva;
            out.hrPatch = hrPatch;
        }
    }

    // 6f) Briefing whole-text-block reader. Hooking this translates the
    //     mission briefing before the byte-wise typewriter splits it, which
    //     replaces the MSVC-only BGMessageBox hook on GCC builds.
    {
        uint32_t ibRva = 0; int ibPatch = 0;
        if (LocateBriefingReaderUniversal(d, secs, ibRva, ibPatch)) {
            out.IniBrief = ibRva;
            out.ibPatch = ibPatch;
        }
    }

    // 7) VQPalette pointer global. VQA_Flag_To_Set_Palette is a tiny setter
    //    with four RIP-relative stores into VQPalette/VQNumBytes/VQSlowpal/
    //    VQPaletteChange followed by `ret`. Two compiler layouts exist:
    //      MSVC: mov [rip],rcx ; mov [rip],edx ; mov [rip],r8b ; mov byte [rip],1 ; ret
    //      GCC : mov byte [rip],1 ; mov [rip],rcx ; mov [rip],edx ; mov [rip],r8b ; ret
    //    The palette pointer is the `mov [rip+disp],rcx` store. The target
    //    global may live in .data (MSVC) or .bss (GCC), so accept both. This
    //    is the authoritative palette source the game itself renders with;
    //    guessing a palette by scanning VQABuf picks up the animated frame
    //    palette and colour tables instead and produces black captions.
    {
        auto inDataOrBss = [&](int64_t target) -> bool {
            for (const auto& ds : secs) {
                if (strncmp(ds.name, ".data", 5) && strncmp(ds.name, ".bss", 4)) continue;
                if (target >= (int64_t)ds.va && target < (int64_t)(ds.va + ds.vsize)) return true;
            }
            return false;
        };
        uint32_t candidate = 0;
        int matches = 0;
        for (const auto& s : secs) {
            if (strncmp(s.name, ".text", 5)) continue;
            size_t begin = s.rawOff, end = begin + s.rawSize;
            if (end > d.size()) end = d.size();
            for (size_t i = begin; i + 28 <= end; ++i) {
                // Locate `mov [rip+disp],rcx` (48 89 0d) and test both layouts.
                if (memcmp(&d[i], "\x48\x89\x0d", 3)) continue;
                int32_t disp = 0; memcpy(&disp, &d[i + 3], 4);
                int64_t target = (int64_t)rvaOf(i) + 7 + disp;
                if (!inDataOrBss(target)) continue;

                // Layout A (MSVC): after rcx store -> edx, r8b, byte 1, ret.
                bool msvc = (d[i + 7] == 0x89 && d[i + 8] == 0x15 &&
                             d[i + 13] == 0x44 && d[i + 14] == 0x88 && d[i + 15] == 0x05 &&
                             d[i + 20] == 0xc6 && d[i + 21] == 0x05 &&
                             d[i + 26] == 0x01 && d[i + 27] == 0xc3);
                // Layout B (GCC): byte 1 first, then rcx store here, edx, r8b, ret.
                // [i-7 .. i-1] = c6 05 xx xx xx xx 01  (7 bytes before rcx store)
                bool gcc = false;
                if (i >= 7) {
                    size_t j = i - 7;
                    gcc = (d[j] == 0xc6 && d[j + 1] == 0x05 && d[j + 6] == 0x01 &&
                           d[i + 7] == 0x89 && d[i + 8] == 0x15 &&
                           d[i + 13] == 0x44 && d[i + 14] == 0x88 && d[i + 15] == 0x05 &&
                           d[i + 20] == 0xc3);
                }
                if (!msvc && !gcc) continue;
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
    if (p.FormatWindowString) {
        fwprintf(f, L"FormatWindowString=0x%08x\n", p.FormatWindowString);
        fwprintf(f, L"fmtPatch=%d\n", p.fmtPatch ? p.fmtPatch : 16);
    }
    if (p.ForceCD)  fwprintf(f, L"ForceCD=0x%08x\n", p.ForceCD);
    if (p.ProgEnd)  fwprintf(f, L"ProgEnd=0x%08x\n", p.ProgEnd);
    if (p.BGMessageBox) fwprintf(f, L"BGMessageBox=0x%08x\n", p.BGMessageBox);
    // True-fix hooks (signature-discovered). Written only when found, so the
    // DLL leaves them disabled when they are absent.
    if (p.ExtractString)  { fwprintf(f, L"ExtractString=0x%08x\n",  p.ExtractString);  fwprintf(f, L"esPatch=%d\n", p.esPatch); }
    if (p.MixRetrieve)    { fwprintf(f, L"MixRetrieve=0x%08x\n",    p.MixRetrieve);    fwprintf(f, L"mrPatch=%d\n", p.mrPatch); }
    if (p.HiresRetrieve)  { fwprintf(f, L"HiresRetrieve=0x%08x\n",  p.HiresRetrieve);  fwprintf(f, L"hrPatch=%d\n", p.hrPatch); }
    if (p.IniBrief)       { fwprintf(f, L"IniBrief=0x%08x\n",       p.IniBrief);       fwprintf(f, L"ibPatch=%d\n", p.ibPatch); }
    if (p.ScorePrintCtor) { fwprintf(f, L"ScorePrintCtor=0x%08x\n", p.ScorePrintCtor); fwprintf(f, L"spPatch=%d\n", p.spPatch); }
    if (p.BuildFrame)     { fwprintf(f, L"BuildFrame=0x%08x\n",     p.BuildFrame);     fwprintf(f, L"bfPatch=%d\n", p.bfPatch); }
    if (p.PlayMovie)      { fwprintf(f, L"PlayMovie=0x%08x\n",      p.PlayMovie);      fwprintf(f, L"pmPatch=%d\n", p.pmPatch); }
    if (p.VQCallBack)     { fwprintf(f, L"VQCallBack=0x%08x\n",     p.VQCallBack);     fwprintf(f, L"vqPatch=%d\n", p.vqPatch); }
    if (p.VQPalettePtr)    fwprintf(f, L"VQPalettePtr=0x%08x\n",    p.VQPalettePtr);
    if (p.VQAOpen)        { fwprintf(f, L"VQAOpen=0x%08x\n",        p.VQAOpen);        fwprintf(f, L"vqaOpenPatch=%d\n", p.vqaOpenPatch); }
    if (p.VQAPlay)        { fwprintf(f, L"VQAPlay=0x%08x\n",        p.VQAPlay);        fwprintf(f, L"vqaPlayPatch=%d\n", p.vqaPlayPatch); }
    fclose(f);
    return true;
}
