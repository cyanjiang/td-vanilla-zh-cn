// Resolve game-internal function/global addresses at injection time.
// The game exe is never patched on disk; all addresses are derived from the
// loaded module base plus a per-build RVA profile.
#ifndef VC_INJECT_SYMBOLS_H
#define VC_INJECT_SYMBOLS_H

#include <cstdint>

struct GameSymbols {
    uint64_t BufferPrint;       // common/font.cpp::Buffer_Print
    uint64_t StringPixelWidth;  // common/font.cpp::String_Pixel_Width
    uint64_t CharPixelWidth;    // common/font.cpp::Char_Pixel_Width(char)
    uint64_t FontHeight;        // char global
    uint64_t FontYSpacing;      // int global, 0 if unknown
    uint64_t ColorXlat;         // unsigned char[16][16] (also the font palette)
    uint64_t ProgEnd;           // startup.cpp::Prog_End(why, fatal), 0 if unknown
    uint64_t ForceCD;           // Force_CD_Available(int), 0 if unknown
    uint64_t BGMessageBox;      // scenario.cpp::BGMessageBox(msg, btn1, btn2)
    uint64_t IniBrief;          // INIClass::Get_TextBlock(ini, "Briefing", buf, size)
    uint64_t VisiblePage;       // GraphicViewPortClass global, 0 if unknown
    uint64_t HiddenPage;        // GraphicViewPortClass global, 0 if unknown
    uint64_t GamePalette;       // PaletteClass (256 RGBClass entries), 0 if unknown
    uint64_t LogicPage;         // GraphicViewPortClass* global, 0 if unknown
    uint64_t WindowList;        // int[9][9] global, 0 if unknown
    uint64_t CcDrawShape;       // CC_Draw_Shape(shapefile, frame, x, y, window, flags, ...)
    uint64_t MixRetrieve;       // MixFileClass<CCFileClass,RCEngine>::Retrieve(name)
    uint64_t HiresRetrieve;     // Hires_Retrieve(name): adds H prefix at 640x400
    uint64_t FrameHeight;       // Get_Build_Frame_Height(shapefile)
    uint64_t ScorePrintCtor;    // ScorePrintClass(int string, int x, int y, ...)
    uint64_t BuildFrame;        // common/keyframe.cpp::Build_Frame(shape, frame, buffer)
    uint64_t TextButtonCtor;    // TextButtonClass(const char* text, ...) for WWMessageBox buttons
    uint64_t TextButtonDraw;    // TextButtonClass::Draw_Me(bool)
    uint64_t ScreenWidth;       // int global, 320 or 640
    uint64_t ExtractString;     // common/dipthong.cpp::Extract_String(data, id), 0 if unknown
    uint64_t PlayMovie;         // tiberiandawn/conquer.cpp::Play_Movie(name, theme, clrscrn)
    uint64_t VQCallBack;        // tiberiandawn/conquer.cpp::VQ_Call_Back(buffer, frame)
    uint64_t VQPalettePtr;      // address of the uint8_t* VQPalette global, 0 if unknown
    uint64_t VQAOpen;           // common/vqatask.cpp::VQA_Open(handle, name, config), 0 if unknown
    uint64_t VQAPlay;           // common/vqatask.cpp::VQA_Play(handle, mode), 0 if unknown
    int      vqaOpenPatchSize;  // instruction boundary for VQA_Open hook
    int      vqaPlayPatchSize;  // instruction boundary for VQA_Play hook
    int      pmPatchSize;       // instruction boundary for Play_Movie hook
    int      vqPatchSize;       // instruction boundary for VQ_Call_Back hook
    int      ccPatchSize;       // instruction boundary for CC_Draw_Shape hook
    int      spPatchSize;       // instruction boundary for ScorePrintClass ctor hook
    int      bfPatchSize;       // instruction boundary for Build_Frame hook
    int      tbPatchSize;       // instruction boundary for TextButtonClass ctor hook
    int      tbdPatchSize;      // instruction boundary for TextButtonClass::Draw_Me hook
    int      hrPatchSize;       // instruction boundary for Hires_Retrieve hook
    int      mrPatchSize;       // instruction boundary for Mix Retrieve hook
    int      extractPatchSize;  // instruction boundary for Extract_String hook
    int      bpPatchSize;       // instruction boundary, >= 14
    int      swPatchSize;       // instruction boundary, >= 14
    int      cwPatchSize;       // instruction boundary, >= 14, 0 if unknown
    int      bgPatchSize;       // instruction boundary, >= 14, 0 if unknown
    int      ibPatchSize;       // instruction boundary for IniBrief hook
    int      swRipDispOffset;   // start of RIP-relative instruction in SW prolog, or -1
    int      profile;           // 1..6 = known build, 7 = signature scan
    bool     tdMapLayoutValid;  // legacy profile fingerprint; no longer used to
                                // write or read build-specific data addresses.
    bool     valid;
};

// `moduleBase` is the loaded exe image base. Reads the in-memory PE headers,
// matches a known build fingerprint (or falls back to byte-signature scan),
// and fills in the hook targets. Returns false when nothing safe was found.
bool ResolveSymbols(uint64_t moduleBase, GameSymbols& out);

const char* SymbolProfileName(int profile);

#endif
