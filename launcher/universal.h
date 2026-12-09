#ifndef TD_UNIVERSAL_H
#define TD_UNIVERSAL_H

#include <cstdint>

struct UniversalProfile {
    uint32_t ts, img;
    uint64_t imageBase;
    uint32_t ColorXlat, FontWidth, FontHeight;
    uint32_t BufferPrint, StringPixelWidth, CharPixelWidth;
    uint32_t FormatWindowString; // tiberiandawn/dialog.cpp::Format_Window_String
    uint32_t ProgEnd, ForceCD, BGMessageBox;
    int bpPatch, swPatch, cwPatch, bgPatch;
    int fmtPatch; // instruction boundary for Format_Window_String hook (>=14)
    int swRipDisp;   // -1 = full patch; >=0 = stop before RIP-relative op (GCC SW at +12)

    // True-fix hooks (signature-discovered; 0 = not found / safely disabled).
    // These are MSVC-prolog signatures; a different compiler will not match and
    // these stay 0, so the game degrades to unpatched English art/score rather
    // than crashing on a guessed address.
    uint32_t ExtractString, MixRetrieve, HiresRetrieve;
    uint32_t ScorePrintCtor, BuildFrame;
    uint32_t IniBrief;   // INIClass::Get_TextBlock(section, buf, size) used for Briefing
    int ibPatch;
    uint32_t PlayMovie, VQCallBack, VQPalettePtr;
    uint32_t VQAOpen, VQAPlay;   // for movies played from a pre-opened VQA handle
    int esPatch, mrPatch, hrPatch, spPatch, bfPatch;
    int pmPatch, vqPatch, vqaOpenPatch, vqaPlayPatch;
};

// Scan a 64-bit vanillatd.exe and discover all hook points without any
// compiler-specific profile. Returns true when the mandatory points were found.
bool AdaptExe(const wchar_t* exePath, UniversalProfile& out);

// Write the discovered profile into the DLL's key=value file format, named by
// exe fingerprint, so the DLL picks it up on injection.
bool WriteProfileFile(const wchar_t* dir, const UniversalProfile& p);

#endif
