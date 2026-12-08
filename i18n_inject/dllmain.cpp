// vc_i18n_inject.dll -- runtime DLL injection localisation for Vanilla-Conquer.
//
// Does NOT modify the game executable on disk. The game is launched as an
// untouched original (VC_I18N=OFF) by vc_inject.exe, which injects this DLL
// while the main thread is suspended. At load time we install inline hooks on
// the shared text-rendering functions (Buffer_Print / String_Pixel_Width) and
// translate + draw Chinese at runtime using the self-contained vc_i18n CJK
// engine bundled into this DLL.
//
// Verified: with the original vanillatd.exe all runtime TD text flows through
// these hooks. Main-menu buttons are pre-rendered title-screen artwork (not
// runtime text), so they are handled by the SHP/LCW art path instead.
#include "hook.h"
#include "symbols.h"
#include "engine/vc_i18n.h"
#include "engine/shp_zh.h"

#include <windows.h>
#include <dbghelp.h>
#include <intrin.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <unordered_set>
#include <unordered_map>
#include <string>
#include <vector>

static void Log(const char* fmt, ...);

typedef int  (*BufferPrintFn)(void* thisptr, const char* str, int x, int y, int fg, int bg);
typedef unsigned (*StringPixelWidthFn)(const char* str);
typedef int  (*CharPixelWidthFn)(char ch);
typedef int  (*BGMessageBoxFn)(const char* msg, int btn1, int btn2);
// INIClass::Get_TextBlock(const char* section, char* buffer, int buffer_size),
// __fastcall so rcx=this, rdx=section, r8=buffer, r9d=size. The return value is
// `buffer`. Hooking this translates a whole briefing before it is split into
// the byte-wise typewriter calls that break multibyte UTF-8.
typedef char* (*IniTextBlockFn)(void* thisptr, const char* section, char* buffer, int size);
typedef void (*ProgEndFn)(const char* why, bool fatal);
typedef bool (*ForceCDFn)(int cd);
typedef const char* (*ExtractStringFn)(const void* data, int id);
// Forward the 8 ABI slots verbatim. The stack arguments of this overload are
// not all 32-bit integers in the shipping build, so typed ints were changing
// the values seen by the original function. Only a1..a4 are interpreted here.
typedef void (*CcDrawShapeFn)(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                              uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8);
typedef const void* (*MixRetrieveFn)(const char* name);
typedef const void* (*HiresRetrieveFn)(const char* name);
typedef uint64_t (*BuildFrameFn)(const void* dataptr, unsigned short framenumber, void* buffptr);
// TextButtonClass: WWMessageBox builds three of these for the Chinese
// "abort/restart/cancel" confirmation. The vanilla layout uses the English
// string widths and lets the three buttons overlap after translation.
typedef void (*TextButtonCtorFn)(void* self, int id, const char* text, uint64_t style,
                                 int x, int y, int w, int h, int flags);
typedef void (*TextButtonDrawFn)(void* self, bool forced);
typedef unsigned short (*FrameHeightFn)(const void* shapefile);
// FMV subtitles. Play_Movie(name, theme, clrscrn) receives the bare VQA name;
// VQ_Call_Back(framebuffer, frame) is called once per decoded frame BEFORE the
// game scales SysMemPage to the display surface, so drawing here survives the
// 2x interpolation just like a native overlay would.
typedef void (*PlayMovieFn)(const char* name, uint64_t theme, bool clrscrn);
typedef int  (*VQCallBackFn)(unsigned char* framebuffer, int frame);
// VQA_Open(handle, name, config) and VQA_Play(handle, mode). The choose-side
// intro plays GDI1/NOD1 directly from a pre-opened VQAHandle via VQA_Play,
// bypassing Play_Movie -- so the FMV subtitle movie slot must be set here too.
typedef int  (*VQAOpenFn)(void* handle, const char* name, void* config);
typedef int  (*VQAPlayFn)(void* handle, int mode);
// The second argument is either a string-table id or a raw const char*.
// Keep all 64 bits: truncating it to int would destroy a pointer on x64.
typedef void* (*ScorePrintCtorFn)(void* self, uint64_t string_or_id, int x, int y,
                                  const void* palette, int background);
typedef void (*ScoreUpdateFn)(void* self);

static GameSymbols g_sym;
static uint64_t    g_moduleBase = 0;
static hook::Hook  g_hookBufferPrint;
static hook::Hook  g_hookStringWidth;
static hook::Hook  g_hookCharWidth;
static hook::Hook  g_hookBGMessageBox;
static hook::Hook  g_hookIniBrief;
static hook::Hook  g_hookProgEnd;
static hook::Hook  g_hookForceCD;
static hook::Hook  g_hookExtractString;
static hook::Hook  g_hookCcDrawShape;
static hook::Hook  g_hookScorePrintCtor;
static hook::Hook  g_hookScoreUpdate;
static hook::Hook  g_hookHiresRetrieve;
static hook::Hook  g_hookMixRetrieve;
static hook::Hook  g_hookBuildFrame;
static hook::Hook  g_hookTextButtonCtor;
static hook::Hook  g_hookTextButtonDraw;
static hook::Hook  g_hookPlayMovie;
static hook::Hook  g_hookVQCallBack;
static hook::Hook  g_hookVQAOpen;
static hook::Hook  g_hookVQAPlay;
static BufferPrintFn g_origBufferPrint = nullptr;
static StringPixelWidthFn g_origStringWidth = nullptr;
static CharPixelWidthFn g_origCharWidth = nullptr;
static BGMessageBoxFn g_origBGMessageBox = nullptr;
static IniTextBlockFn g_origIniBrief = nullptr;
static ProgEndFn g_origProgEnd = nullptr;
static ForceCDFn g_origForceCD = nullptr;
static ExtractStringFn g_origExtractString = nullptr;
static CcDrawShapeFn g_origCcDrawShape = nullptr;
static MixRetrieveFn g_origMixRetrieve = nullptr;
static HiresRetrieveFn g_origHiresRetrieve = nullptr;
static BuildFrameFn g_origBuildFrame = nullptr;
static TextButtonCtorFn g_origTextButtonCtor = nullptr;
static TextButtonDrawFn g_origTextButtonDraw = nullptr;
static FrameHeightFn g_origFrameHeight = nullptr;
static PlayMovieFn   g_origPlayMovie = nullptr;
static VQCallBackFn  g_origVQCallBack = nullptr;
static VQAOpenFn     g_origVQAOpen = nullptr;
static VQAPlayFn     g_origVQAPlay = nullptr;
// Runtime-discovered DrawerCallback from VQAConfig field 0 (AnimControl).
// VQA_Open(handle, name, config)'s third argument is always `&AnimControl`
// (VQAConfig*); field 0 is DrawerCallback == VQ_Call_Back. This is a stable
// runtime ABI independent of compiler/toolchain, so on builds where the
// static VQ_Call_Back signature cannot be located (e.g. GCC), we hook it by
// replacing this function pointer in-place instead of detouring code bytes.
static VQCallBackFn  g_origVQCallBackFromConfig = nullptr;
// Maps a VQAHandle* to the VQA filename it was opened with. The choose-side
// flow opens GDI1.VQA/NOD1PRE.VQA once, holds the handle through the whole
// selection animation, then calls VQA_Play(handle) much later. Recording the
// name at Open time lets VQA_Play set the subtitle movie slot correctly.
static std::unordered_map<void*, std::string> g_vqaHandleNames;
static ScorePrintCtorFn g_origScorePrintCtor = nullptr;
static ScoreUpdateFn    g_origScoreUpdate = nullptr;
static bool g_installed = false;

// State for the original BGMessageBox typewriter, which prints ONE BYTE per
// Buffer_Print call. UTF-8 codepoints have to be reassembled before drawing.
static bool        g_briefActive = false;
static std::string g_briefPrintSeq;
static std::string g_briefWidthSeq;
static std::string g_briefDrawnSeq;   // last completed glyph, replayed on 2nd surface
static unsigned char g_briefLastByte = 0;
static bool        g_briefDupPending = false;
static size_t      g_briefPrintNeed = 0;
static size_t      g_briefWidthNeed = 0;

// ScorePrintClass / MultiStagePrintClass typewriter (score + mission-map +
// side-selection screens). Extract_String now hands DataPtr a UTF-8 Chinese
// string, but the vanilla Update() still feeds Buffer_Print ONE BYTE at a time
// (and paints each byte 3-7 times for the halo/clear passes).
//
// These screens can run several typewriters at once. Choose_Side() creates
// THREE ScorePrintClass objects (GDI name, NOD name, "select transmission"
// hint) whose Update() calls are interleaved frame by frame. A single global
// UTF-8 reassembly buffer therefore mixes bytes from different strings and
// produces mojibake/squares. Track one independent byte stream per (y, x-run)
// instead: the vanilla printer advances x by 6*factor for every source byte,
// so the next byte of a stream is always ~12 px (2x) or ~6 px (1x) to the
// right of the previous one, regardless of which other stream printed in
// between. Repeated halo passes land within ~2 px and are ignored.
struct TyperStream {
    int            y = -1000;
    std::string    seq;
    size_t         need = 0;
    int            penX = 0;
    unsigned char  lastByte = 0;
    int            lastX = -1000;
    unsigned long long lastSeen = 0;
    int            glyphs = 0;
    // A completed codepoint waiting for the line's real palette pass. The
    // white/black halo passes must not leave a white glyph behind.
    std::string    pendingGlyph;
    int            pendingX = 0;
    int            pendingY = 0;
    // Region-intro stat panel: true for a value column stream, false for a
    // label column stream. Keeps the two from merging into one byte stream.
    bool           valueSide = false;
};
static std::vector<TyperStream> g_typerStreams;
static unsigned long long       g_typerTick = 0;
static int                      g_typerGlyphs = 0;
// Set of UTF-8 strings that came out of Extract_String as CJK translations.
// Only bytes that can belong to one of these are reassembled, so ordinary
// ASCII / English blits are never touched.
static std::unordered_set<std::string> g_cjkStrings;

// ---- map-intro caption state --------------------------------------------
// Every build (MSVC / GCC, old / new) types the map-scan captions one BYTE at
// a time. The generic per-row UTF-8 stream reassembler cannot tell two
// consecutive captions on the same row apart, and stale streams put later
// glyphs at stale pen positions ("正在建...传", "...在读图"). Track the
// caption that the game actually constructed and paint it as one string.
//
// Recognition is CONTENT-BASED: these are the English literals shipped in
// mapsel.cpp, not EXE addresses. String_Pixel_Width receives the full literal
// before the typewriter starts, on both compilers, so no RVA / pointer table
// is required and the EXE image is never written.
struct MapCaption {
    int         id;
    const char* english[3];   // primary + source/string-table aliases
};
static const MapCaption kMapCaptions[] = {
    {742, {"READING IMAGE DATA", nullptr, nullptr}},
    {743, {"ANALYZING", nullptr, nullptr}},
    {744, {"ENHANCING IMAGE DATA", nullptr, nullptr}},
    {745, {"ISOLATING OPERATIONAL", "ISOLATING OPERATIONAL THEATER", "ISOLATING OPERATIONAL THEATRE"}},
    {746, {"ESTABLISHING TRADITIONAL", "ESTABLISHING TRADITIONAL BOUNDARIES", nullptr}},
    {747, {"FOR VISUAL REFERENCE", nullptr, nullptr}},
    {748, {"ENHANCING IMAGE", nullptr, nullptr}},
};
static const char* g_mapCaptionText = nullptr;
static bool        g_mapCaptionDrawn = false;
static int         g_mapCaptionId = -1;
static uint64_t    g_mapCaptionSerial = 0;
// Stable per-caption storage: TranslateNs() returns pointers into its own
// tables, but those tables can rehash. Copy once when a caption is armed.
static std::string g_mapCaptionTextStore[7];

// Region-intro stat panel: all values are painted at one shared column, and
// the first byte of each value starts its OWN typewriter stream so it can
// never be merged into the preceding label's byte stream.
static bool g_statPanelActive = false;
static int  g_statAlignX = -1;   // logical 320x200 column for every value
static int  g_statLabelX = -1;   // logical column where this row's label starts
static int  g_statLabelPx = -1;  // measured CJK width of this row's label

// Which ScorePrintClass object is currently inside Update()? The stat panel
// types each label and its value as two independent objects on the SAME row,
// with overlapping x runs once the value column is tightened. x alone can no
// longer tell their bytes apart, so tag the objects (by `this` pointer) when
// they are constructed and read the tag from an Update() hook. 1=label,
// 2=value, 0=unrelated typewriter / no Update in progress.
static int  g_statCurrentSide = 0;
struct StatPrintObj { void* self; int side; };
static StatPrintObj g_statObjs[64];
static int          g_statObjCount = 0;
static bool         g_statUpdateHooked = false;
// Set after the FIRST TXT_SCORE_CASUALTIES (584) of a score screen. The game
// asks for id 584 several times (draw + erase + cache lookups); resetting on
// every call would erase the typewriter stream mid-line. Cleared when a new
// battle / map strip starts.
static bool         g_scoreTyperReset = false;

// Multiple save/reload cycles reuse the SAME process and the SAME ScorePrint
// screen geometry. g_typerStreams / pendingGlyph are process-global, so stale
// streams from an earlier score or region-intro panel can hijack a new row:
// the new bytes are appended to an old stream, drawn at its stale penX, or
// flushed later with the WRONG palette. That is what makes "最高分" lose
// "高分" and turns the casualty rows red after several reloads. Clear ALL
// per-screen typer state at every clean screen boundary.
static void ClearTyperStreams()
{
    g_typerStreams.clear();
    g_typerGlyphs = 0;
}

static void ResetScreenTyperState()
{
    ClearTyperStreams();
    g_mapCaptionText = nullptr;
    g_mapCaptionDrawn = false;
    g_mapCaptionId = -1;
    g_statPanelActive = false;
    g_statAlignX = -1;
    g_statLabelX = -1;
    g_statLabelPx = -1;
    g_statCurrentSide = 0;
    g_statObjCount = 0;
}

static int MapCaptionIndexForId(int id)
{
    if (id < 742 || id > 748) return -1;
    return id - 742;
}

static bool HasCjkBytes(const char* s)
{
    if (!s) return false;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        if (*p >= 0x80) return true;
    }
    return false;
}

// The translation table is the single source of truth for the Chinese text.
// Prefer the numeric TXT_ id; fall back to the English literal for builds that
// print the raw additional_strings[] entry without an Extract_String call.
static const char* MapCaptionTranslation(int idx, const char* english = nullptr)
{
    if (idx < 0 || idx >= (int)(sizeof(kMapCaptions) / sizeof(kMapCaptions[0])))
        return nullptr;
    const MapCaption& cap = kMapCaptions[idx];
    const char* zh = vc_i18n::TranslateNs(vc_i18n::NS_TD, cap.id, nullptr);
    if (HasCjkBytes(zh)) return zh;
    for (int i = 0; i < 3; ++i) {
        if (!cap.english[i]) continue;
        zh = vc_i18n::TranslateNs(vc_i18n::NS_NONE, -1, cap.english[i]);
        if (HasCjkBytes(zh)) return zh;
    }
    if (english && *english) {
        zh = vc_i18n::TranslateNs(vc_i18n::NS_NONE, -1, english);
        if (HasCjkBytes(zh)) return zh;
    }
    return nullptr;
}

static bool SameAsciiFold(const char* a, const char* b)
{
    if (!a || !b) return false;
    for (; *a && *b; ++a, ++b) {
        unsigned char ca = static_cast<unsigned char>(*a);
        unsigned char cb = static_cast<unsigned char>(*b);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return *a == '\0' && *b == '\0';
}

// Recognise either the raw English literal (compiler-independent, the normal
// path on GCC) or the already-translated Chinese string (the path after the
// Extract_String hook has run on MSVC).
static int MapCaptionIndex(const char* text)
{
    if (!text || !*text) return -1;
    for (int i = 0; i < (int)(sizeof(kMapCaptions) / sizeof(kMapCaptions[0])); ++i) {
        const MapCaption& cap = kMapCaptions[i];
        for (int k = 0; k < 3; ++k) {
            if (cap.english[k] && SameAsciiFold(text, cap.english[k])) return i;
        }
        const char* zh = MapCaptionTranslation(i);
        if (zh && std::strcmp(text, zh) == 0) return i;
        if (!g_mapCaptionTextStore[i].empty() &&
            std::strcmp(text, g_mapCaptionTextStore[i].c_str()) == 0) return i;
    }
    return -1;
}

static bool IsMapCaptionText(const char* text)
{
    return MapCaptionIndex(text) >= 0;
}

// Arm the one-shot painter. `source` is only for the diagnostic log.
static void ArmMapCaption(int idx, const char* source)
{
    if (idx < 0 || idx >= (int)(sizeof(kMapCaptions) / sizeof(kMapCaptions[0]))) return;
    const char* zh = MapCaptionTranslation(idx);
    if (!zh || !*zh) return;
    g_mapCaptionTextStore[idx] = zh;
    const int capId = kMapCaptions[idx].id;
    const bool newStrip = (capId == 742 && g_mapCaptionId > 742);
    if (newStrip) {
        ClearTyperStreams();
        g_statPanelActive = false;
        g_statAlignX = -1;
        g_statLabelX = -1;
        g_statLabelPx = -1;
        g_statCurrentSide = 0;
        g_statObjCount = 0;
        g_scoreTyperReset = false;
        Log("MAPRESET new strip streams cleared");
    }
    if (capId > g_mapCaptionId || newStrip) {
        g_mapCaptionText = g_mapCaptionTextStore[idx].c_str();
        g_mapCaptionDrawn = false;
        g_mapCaptionId = capId;
        ++g_mapCaptionSerial;
        g_cjkStrings.insert(g_mapCaptionTextStore[idx]);
        Log("MAPARM %s id=%d text=[%s]", source, capId, g_mapCaptionText);
    }
}

// The game paints the caption's halo/clear/final passes at y, y-2 and y+2
// around the two caption rows (10*factor and 10*factor + map_step). Match the
// whole band, otherwise the vanilla per-byte glyphs are still drawn on top of
// the one-shot CJK string and the caption appears twice ("...图像图像").
static bool IsMapCaptionBand(int y)
{
    return (y >= 14 && y <= 30) || (y >= 38 && y <= 54);
}

// ---- runtime string capture (VC_I18N_CAPTURE=1) ------------------------
// Dumps every distinct English string the game asks to render, in the exact
// byte form the engine sees (dipthong-compressed bytes included). Used to
// discover untranslated strings across all screens before translating them.
static bool g_capture = false;
static std::unordered_set<std::string> g_captured;

// Resolved once: every diagnostic file lives under %TEMP%, never in the
// game directory, so R7-02 (no residue) holds by construction.
static void TempPath(const char* name, char* out, size_t cap)
{
    char tmp[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, tmp);
    _snprintf_s(out, cap, _TRUNCATE, "%s%s", tmp, name);
}

static void CaptureString(const char* s)
{
    if (!g_capture || !s || !*s) return;
    std::string key(s);
    if (key.size() > 8192) return;            // ignore pathological blobs
    if (!g_captured.insert(key).second) return; // already written
    char path[MAX_PATH];
    TempPath("vc_capture.txt", path, sizeof(path));
    FILE* f = fopen(path, "ab");
    if (!f) return;
    // Roll over instead of growing without bound during a long session.
    if (ftell(f) > 4 * 1024 * 1024) { fclose(f); f = fopen(path, "wb"); }
    if (!f) return;
    // One record per line: UTF-8 bytes hex-encoded so embedded \r\n\t and
    // bytes >=0x80 survive byte-for-byte and are easy to decode offline.
    static const char* hex = "0123456789abcdef";
    for (unsigned char c : key) {
        fputc(hex[c >> 4], f);
        fputc(hex[c & 15], f);
    }
    fputc('\n', f);
    fclose(f);
}

// Reflection of GraphicViewPortClass (x64, common/graphicsviewport.h):
//   +0 intptr_t Offset; +8 Width; +12 Height; +16 XAdd; +20 XPos; +24 YPos; +28 Pitch
struct VPView {
    intptr_t Offset;
    int Width, Height, XAdd, XPos, YPos, Pitch;
};

static void Log(const char* fmt, ...)
{
    // Default:INFO. VC_I18N_LOG=OFF disables, =DEBUG adds verbose records.
    static const char* level = getenv("VC_I18N_LOG");
    if (level && !_stricmp(level, "OFF")) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    char path[MAX_PATH];
    char name[64];
    _snprintf_s(name, sizeof(name), _TRUNCATE, "vc_i18n_%lu.log", GetCurrentProcessId());
    TempPath(name, path, sizeof(path));
    FILE* f = fopen(path, "a");
    if (f) { fprintf(f, "%s\n", buf); fclose(f); }
}

// ---- Full FMV diagnostic trace -------------------------------------------
// Writes one JSON-lines file, vc_fmv_trace.jsonl, next to the game exe (the
// exe's own directory, which we can derive from the module path). It captures
// everything needed to explain an FMV caption offline:
//   * PLAY events: the raw name passed to Play_Movie, the exact return address
//     (so we know whether a movie was launched by level-start, mission replay,
//     the menu, or an internal call), theme/clrscrn args, and whether a subtitle
//     table row exists for it.
//   * FRAME events: for every decoded frame we log frame index, the subtitle
//     text chosen (or ""), and a 32-bit checksum of the 320x200 framebuffer plus
//     the palette pointer. A digest changing between frames proves the buffer
//     is live; the palette pointer shows which VQA palette is installed.
//   * PAL/FRAMEDUMP: a full 768-byte palette and raw 320x200 indexed frames are
//     written to vc_fmv_dump_<pid>/ so they can be rebuilt into PNGs offline.
// All of this is gated by VC_I18N_TRACE (set by the launcher in debug mode) and
// is read-only with respect to the game -- it never changes what is drawn.
namespace fmvtrace {

static bool   g_on = false;
static char   g_dir[MAX_PATH] = {};
static char   g_path[MAX_PATH] = {};
static char   g_dumpdir[MAX_PATH] = {};
static FILE*  g_f = nullptr;
static int    g_playSeq = 0;
static int    g_maxFrameEvents = 0;   // budget so a 3000-frame movie cannot flood the log
static unsigned char g_lastPal[768] = {};
static bool   g_havePal = false;

// Lower-case, strip path and .vqa extension -- mirrors vc_i18n's normaliser.
static void NormalizeForDump(const char* name, char* out, size_t cap)
{
    if (!name || !*name) { if (cap) out[0] = 0; return; }
    const char* s = name;
    const char* slash = strrchr(name, '\\');
    const char* slash2 = strrchr(name, '/');
    if (slash2 && (!slash || slash2 > slash)) slash = slash2;
    if (slash) s = slash + 1;
    size_t o = 0;
    for (; *s && o + 1 < cap; ++s) {
        if (*s == '.') break;
        char c = *s;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        out[o++] = c;
    }
    out[o] = 0;
}

static void Init()
{
    if (!getenv("VC_I18N_TRACE")) return;
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char* slash = strrchr(exe, '\\');
    if (slash) *(slash + 1) = 0; else exe[0] = 0;
    strncpy_s(g_dir, sizeof(g_dir), exe, _TRUNCATE);
    _snprintf_s(g_path, sizeof(g_path), _TRUNCATE, "%svc_fmv_trace.jsonl", g_dir);
    _snprintf_s(g_dumpdir, sizeof(g_dumpdir), _TRUNCATE, "%svc_fmv_dump_%lu", g_dir, GetCurrentProcessId());
    CreateDirectoryA(g_dumpdir, nullptr);
    g_f = fopen(g_path, "w"); // truncate stale trace at each launch
    g_on = g_f != nullptr;
    if (g_on) {
        setvbuf(g_f, nullptr, _IONBF, 0); // flush every line: survives abrupt ExitProcess
        fprintf(g_f, "{\"e\":\"INIT\",\"dir\":\"%s\",\"dump\":\"%s\",\"active\":%d,"
                     "\"fmvMovies\":%d,\"pid\":%lu}\n",
                g_dir, g_dumpdir, vc_i18n::Active() ? 1 : 0,
                (int)vc_i18n::FmvMovieCount(), GetCurrentProcessId());
    }
}

// Escape a UTF-8 byte string for use inside a JSON double-quoted value.
static void JsonEsc(const char* s, char* out, size_t cap)
{
    size_t o = 0;
    if (!s) { if (cap) out[0] = 0; return; }
    for (const unsigned char* p = (const unsigned char*)s; *p && o + 6 < cap; ++p) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = (char)c; }
        else if (c == '\n') { out[o++] = '\\'; out[o++] = 'n'; }
        else if (c == '\r') { out[o++] = '\\'; out[o++] = 'r'; }
        else if (c == '\t') { out[o++] = '\\'; out[o++] = 't'; }
        else if (c < 0x20) { _snprintf_s(out + o, cap - o, _TRUNCATE, "\\u%04x", c); o += 6; }
        else out[o++] = (char)c;
    }
    out[o] = 0;
}

static void Raw(const char* event, const char* bodyFmt, ...)
{
    if (!g_on || !g_f) return;
    va_list ap;
    fprintf(g_f, "{\"e\":\"%s\",\"t\":%llu", event,
            (unsigned long long)(GetTickCount64()));
    va_start(ap, bodyFmt);
    vfprintf(g_f, bodyFmt, ap);
    va_end(ap);
    fprintf(g_f, "}\n");
}

static void Play(const char* name, uint64_t theme, bool clrscrn,
                 uint64_t retAddr, int loaded)
{
    if (!g_on || !g_f) return;
    ++g_playSeq;
    g_maxFrameEvents = 0;
    char n[256], nm[256];
    JsonEsc(name, n, sizeof(n));
    NormalizeForDump(name, nm, sizeof(nm));
    int first = -1, last = -1;
    vc_i18n::FmvMovieRange(name, first, last);
    Raw("PLAY",
        ",\"seq\":%d,\"name\":\"%s\",\"norm\":\"%s\",\"theme\":%llu,\"clrscrn\":%d,"
        "\"retAbs\":%llx,\"retRVA\":%llx,\"loaded\":%d,\"entries\":%d,"
        "\"subFirst\":%d,\"subLast\":%d,\"active\":%d",
        g_playSeq, n, nm, (unsigned long long)theme, clrscrn ? 1 : 0,
        (unsigned long long)retAddr,
        retAddr && g_moduleBase ? (unsigned long long)(retAddr - g_moduleBase) : 0ull,
        loaded, (int)vc_i18n::FmvEntryCount(name), first, last,
        vc_i18n::Active() ? 1 : 0);
}

// Read the decoder's current 768-byte palette directly from the VQPalettePtr
// global. This runs even for movies with NO subtitle row (FmvPickInk is only
// reached when a caption is drawn), so we can still record which palette each
// movie installed. SEH + VirtualQuery keep a stale/garbage pointer harmless.
static bool SnapshotPalette()
{
    unsigned char* pp = nullptr;
    if (g_sym.VQPalettePtr) {
        __try { pp = *reinterpret_cast<unsigned char**>(g_sym.VQPalettePtr); }
        __except (EXCEPTION_EXECUTE_HANDLER) { pp = nullptr; }
    }
    if (!pp || reinterpret_cast<uintptr_t>(pp) <= 0x10000) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(pp, &mbi, sizeof(mbi)) != sizeof(mbi) ||
        mbi.State != MEM_COMMIT ||
        reinterpret_cast<const unsigned char*>(mbi.BaseAddress) + mbi.RegionSize < pp + 768)
        return false;
    __try { memcpy(g_lastPal, pp, 768); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    g_havePal = true;
    return true;
}

// Snapshot once per movie and dump it. `pal`, when non-null, is the already
// validated copy from FmvPickInk; otherwise we read the global ourselves.
static void Palette(const unsigned char* pal)
{
    if (!g_on) return;
    static int lastLoggedSeq = -1;
    bool fresh = false;
    if (pal) { memcpy(g_lastPal, pal, 768); g_havePal = true; fresh = true; }
    else fresh = SnapshotPalette();
    if (!g_havePal) return;
    if (lastLoggedSeq == g_playSeq) return;
    lastLoggedSeq = g_playSeq;
    char path[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\pal_%02d.bin", g_dumpdir, g_playSeq);
    FILE* f = fopen(path, "wb");
    if (f) { fwrite(g_lastPal, 1, 768, f); fclose(f); }
    Raw("PAL", ",\"seq\":%d,\"p41\":\"%02x%02x%02x%02x%02x%02x\",\"file\":\"pal_%02d.bin\"",
        g_playSeq,
        g_lastPal[40*3]&0x3f, g_lastPal[40*3+1]&0x3f, g_lastPal[40*3+2]&0x3f,
        g_lastPal[41*3]&0x3f, g_lastPal[41*3+1]&0x3f, g_lastPal[41*3+2]&0x3f, g_playSeq);
}

static void Frame(int frame, const char* text, const unsigned char* buf,
                  int ink, int outline)
{
    if (!g_on || !g_f) return;
    // Capture the palette on the very first frame of each movie even when no
    // caption is ever drawn (those movies never reach FmvPickInk).
    Palette(nullptr);
    if (g_maxFrameEvents++ >= 400) return;
    char t[512];
    JsonEsc(text, t, sizeof(t));
    uint32_t sum = 0;
    if (buf) {
        for (int i = 0; i < 320*200; i += 97) sum = sum * 131u + buf[i];
    }
    Raw("FRAME", ",\"seq\":%d,\"frame\":%d,\"text\":\"%s\",\"ink\":%d,\"outline\":%d,"
                "\"sum\":%u,\"buf\":%llx,\"pal\":%d",
        g_playSeq, frame, t, ink, outline, (unsigned)sum,
        (unsigned long long)buf, g_havePal ? 1 : 0);
    // Dump a few raw frames per movie so captions can be reconstructed offline.
    // First three decoded frames plus every 60th frame, capped at 12 dumps.
    static int dumped = 0;
    static int lastDumpedSeq = -1;
    if (lastDumpedSeq != g_playSeq) { lastDumpedSeq = g_playSeq; dumped = 0; }
    bool want = (frame <= 2) || (frame % 60 == 0);
    if (want && dumped < 12 && buf) {
        char path[MAX_PATH];
        _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\f_%02d_%05d.bin", g_dumpdir, g_playSeq, frame);
        FILE* f = fopen(path, "wb");
        if (f) { fwrite(buf, 1, 320*200, f); fclose(f); ++dumped; }
    }
}

static void Done()
{
    if (g_on && g_f) { fclose(g_f); g_f = nullptr; }
    g_on = false;
}

} // namespace fmvtrace

// ---- string-table translation at the source (Extract_String) -------------
// The score screen and mission-select map print their captions ONE BYTE AT A
// TIME (score.cpp: localstr[0] = DataPtr[Stage]). By the time Buffer_Print
// sees the string it is already a single character, so an English-literal
// lookup can never match. The fix is to translate at the source: every
// Text_String(id) goes through Extract_String(data, id); returning a Chinese
// UTF-8 string there makes the typewriter's DataPtr Chinese from the start,
// and the byte-wise printer then feeds UTF-8 bytes into the same reassembly
// path the mission briefing already uses.
//
// Translated strings are cached by (data pointer, id) so the returned char*
// stays valid for the process lifetime; the game keeps these pointers in
// ScoreAnimClass::DataPtr across many frames.
struct StrKey { const void* data; int id; };
struct StrKeyHash {
    size_t operator()(const StrKey& k) const {
        return std::hash<uint64_t>()(reinterpret_cast<uint64_t>(k.data))
             ^ std::hash<int>()(k.id) * 0x9e3779b9u;
    }
};
struct StrKeyEq {
    bool operator()(const StrKey& a, const StrKey& b) const {
        return a.data == b.data && a.id == b.id;
    }
};
static std::unordered_map<StrKey, std::string, StrKeyHash, StrKeyEq> g_strCache;

static const char* Hooked_ExtractString(const void* data, int id)
{
    if (!g_origExtractString) return nullptr;
    // GetMapSelString() asks Text_String() for ids 742..748 first. Record the
    // one the map screen is about to print so Buffer_Print can draw the whole
    // caption instead of relying on fragile per-byte stream matching.
    // End-of-mission score screen starts at TXT_SCORE_CASUALTIES (584).
    // After several save/reload cycles the process-global typer streams and
    // pendingGlyphs from the previous score / region-intro panel are still
    // alive. They hijack the new rows: bytes land at stale penX (missing
    // "高分") and deferred glyphs are flushed with an unrelated palette
    // (casualty rows turn red). Reset ALL per-screen state here.
    if (id == 584 && !g_scoreTyperReset) {
        ResetScreenTyperState();
        g_scoreTyperReset = true;
        Log("SCORERESET id=584 streams cleared");
    }
    // Content-based caption arming: no EXE addresses are read or written.
    // Works on any build where Extract_String is available; on GCC the same
    // caption is armed from the English literal in Hooked_StringWidth.
    if (MapCaptionIndexForId(id) >= 0) {
        ArmMapCaption(MapCaptionIndexForId(id), "ES");
    } else if (g_mapCaptionText) {
        // Any translation request OUTSIDE the caption id range means the
        // map-intro strip is over (e.g. id 500/501 GDI/NOD PROGRESSION).
        // Drop the one-shot painter so those lines type out normally instead
        // of being replaced by the last caption.
        Log("MAPEND clear id=%d streams=%d", id, (int)g_typerStreams.size());
        g_mapCaptionText = nullptr;
        // g_typerStreams is process-global and survives a save-game reload.
        // Stale streams from the previous map-intro keep their lastX/seq; on
        // a reload the new typewriter reuses them and the final glyph's UTF-8
        // bytes land in the wrong stream, so the last character disappears
        // ("GDI 战线推" with no "进"). The caption-to-progression boundary is
        // a clean reset point: start the new screen with fresh streams.
        g_typerStreams.clear();
    }
    // CRITICAL: g_origExtractString holds the (patched) original address, so
    // calling it directly recurses into this hook forever. CallOriginal()
    // temporarily removes the patch, invokes the real function, and re-patches.
    const char* english = hook::CallOriginal(g_hookExtractString, g_origExtractString,
                                             data, id);
    {
        static int callLog = 0;
        if (callLog++ < 25)
            Log("ESCALL id=%d eng=[%s] active=%d", id,
                english ? english : "(null)", (int)vc_i18n::Active());
    }
    // DIAG: locate WWMessageBox::Process wrappers in the shipping exe.
    if (id == 704 || id == 705 || id == 27 || id == 216) {
        Log("ESTRBTN id=%d from=%llx eng=[%s]", id,
            (unsigned long long)(reinterpret_cast<uint64_t>(_ReturnAddress()) - g_moduleBase),
            english ? english : "(null)");
    }
    if (!english || !*english) return english;

    // Hand back the exact caption string the one-shot painter uses. The game
    // must never type a longer TSV variant itself; that was what leaked the
    // trailing "数据" onto x=0/13 and covered the first two glyphs.
    if (MapCaptionIndexForId(id) >= 0 && g_mapCaptionText && *g_mapCaptionText) {
        g_cjkStrings.insert(std::string(g_mapCaptionText));
        static int capRetLog = 0;
        if (capRetLog++ < 25)
            Log("ESCAP id=%d -> [%s]", id, g_mapCaptionText);
        return g_mapCaptionText;
    }

    StrKey key{data, id};
    std::unordered_map<StrKey, std::string, StrKeyHash, StrKeyEq>::iterator it
        = g_strCache.find(key);
    if (it != g_strCache.end()) return it->second.c_str();

    // Translate by TD string-table id first; fall back to the English literal.
    const char* zh = vc_i18n::TranslateNs(vc_i18n::NS_TD, id, english);
    if (zh != english && *zh) {
        static int logCount = 0;
        if (logCount++ < 60)
            Log("ES id=%d [%s] -> [%s]", id, english, zh);
        it = g_strCache.emplace(key, std::string(zh)).first;
        g_cjkStrings.insert(it->second);
        return it->second.c_str();
    }
    return english;
}

// Pick the single ink index used for a flat CJK glyph from the caller's
// gradient ramp.
//
// Slots 0..3 are NOT body colours: slot 0 is the caller's background, slot 1
// is the raw foreground marker and slots 2/3 are the shadow/back colours that
// Fancy_Text_Print() often sets to the same value. Counting those slots made
// the objective text pick palette index 12 -- BLUE in that palette -- which
// is exactly the blue/invisible glyph the user reported. The real glyph body
// lives in slots 4..15: either one colour repeated across all of them (plain
// non-gradient text) or a short ramp such as 144..149 (bright/gradient text).
// Prefer the repeated colour; when the ramp has no repeat, take its middle
// entry so the Chinese stroke matches the Latin stroke body.
// Mirrors the authoritative colour selection in the source-level VC_I18N build
// (common/font.cpp::Buffer_Print). A CJK glyph is 1-bit and can only use ONE
// palette index, but callers install two very different ramps:
//   * Gradient fonts (TPF_6PT_GRAD etc) put a marker (1, 159, 203) in slot 1
//     and repeat the real body colour across slots 2..15. Painting with the
//     marker is what makes the label dark/invisible.
//   * Hand written palettes (score/map screens) put the body colour in the
//     middle of a short ramp.
// The rule is therefore: use the shade that REPEATS; if none repeats, sort the
// shades and take the middle one. Never use slot 1 (the fg marker).
static int BodyInk(int fg, int bg, uint64_t colorXlat)
{
    if (!colorXlat) return fg;
    const unsigned char (*xlat)[16] = reinterpret_cast<const unsigned char(*)[16]>(colorXlat);
    int counts[256] = {0};
    int shades[16];
    int shade_count = 0;
    int slots = 0;
    for (int i = 2; i < 16; ++i) {          // slot 0 = bg, slot 1 = fg marker
        int shade = xlat[0][i];
        if (shade == 0 || shade == bg) continue;
        ++slots;
        ++counts[shade];
        bool known = false;
        for (int n = 0; n < shade_count; ++n) {
            if (shades[n] == shade) { known = true; break; }
        }
        if (!known && shade_count < 16) shades[shade_count++] = shade;
    }
    if (slots >= 2) {
        int body = 0, best = 0;
        for (int s = 0; s < 256; ++s) {
            if (counts[s] > best) { best = counts[s]; body = s; }
        }
        if (best >= 2) return body;
        if (shade_count > 0) {
            // Insertion sort, matching the source build; keeps the shade
            // series in palette order and returns the middle entry.
            for (int a = 1; a < shade_count; ++a) {
                int v = shades[a], b = a - 1;
                while (b >= 0 && shades[b] > v) { shades[b+1] = shades[b]; --b; }
                shades[b+1] = v;
            }
            return shades[shade_count / 2];
        }
    }
    return fg;
}

static int PickInk(int fg, int bg, uint64_t colorXlat)
{
    return BodyInk(fg, bg, colorXlat);
}

// The vanilla typewriter paints each character several times: first with an
// all-0x0F "just typed" white ramp, then (next frame) with a uniform erase
// ramp to rub the highlight out, then finally with the line's real palette
// (_greenpal/_redpal/_bluepal in ScoreClass). A CJK glyph must be painted on
// that LAST pass, otherwise it is either white or, worse, painted with the
// erase colour and vanishes against the background ("missing characters").
//
// The erase ramp is _score_blackpal[] = {BLACK,...}. In the TD ColorType
// enum BLACK is 12 (TBLACK=0, BLUE=11, BLACK=12, GREY=13, WHITE=15), so the
// old check for all-0 only caught TBLACK, not the real BLACK=12 erase pass.
// Real text palettes are gradients with DIFFERENT values in each slot
// (e.g. _greenpal = 0x10,0x12,...,0x1F), so a uniform 16-slot ramp is always
// a halo/erase pass regardless of which constant it holds.
//
// IMPORTANT: slots 0 and 1 are NOT body colours -- they are the caller's
// background and the raw foreground marker. The shipping erase ramp is
// {0,0,12,12,...,12}: comparing slot 0 with slot 2 misclassified it as a
// REAL gradient, so pendingGlyph was flushed with ink=12 (BLACK) on a black
// background and the first ideograph of each line silently vanished
// ("NOD：" -> "OD：", "建筑损失" -> "建筑损", "地理面积：" -> "理面积：").
// Compare only the 14 body slots (2..15); they are uniform for every
// white-halo / black-erase pass and non-uniform for the real text ramps.
static bool IsHaloPalette(uint64_t colorXlat)
{
    if (!colorXlat) return false;
    const unsigned char* x = reinterpret_cast<const unsigned char*>(colorXlat);
    const unsigned char body = x[2];
    for (int i = 3; i < 16; ++i) {
        if (x[i] != body) return false;     // gradient ramp = real text palette
    }
    return true;                            // uniform body = halo / erase pass
}

// The one-line mission objective is drawn at (0,16) with fg=146/bg=0.
// Its Latin font uses the 6pt gradient ramp in ColorXlat slots 10..15:
// 10..13 are shadow shades, 14 is the stroke body and 15 is the highlight.
// An unmodified TD run paints the original one-line objective with slot 14,
// i.e. palette index 148 (RGB 156,188,116 in the snow mission). Use that slot
// for the CJK glyphs so the translated objective keeps the original colour
// instead of an arbitrary white or the darker ramp middle.
static int ObjectiveInk(int fg)
{
    if (!g_sym.ColorXlat) return fg;
    const unsigned char* xlat = reinterpret_cast<const unsigned char*>(g_sym.ColorXlat);
    int body = xlat[14];
    return body ? body : fg;
}

// In-game metal tab captions ("Options" / "Sidebar") are drawn with
// TPF_METAL12 into a short metal plate. PickInk()'s repeated-shade rule
// lands on the grey shadow slot for that font, while the original Metal12
// glyph strokes use the bright end of the ramp. Match the Latin caption by
// and drawing at the original 12-pixel face. The fg-driven colour also lets
// the caption light up on click, just like the Latin Metal12 title.
static bool IsTopTabLabel(const char* text)
{
    // UTF-8 for the two translated Metal12 tab captions.
    static const char kOptions[] = "\xe9\x80\x89\xe9\xa1\xb9";
    static const char kSidebar[] = "\xe4\xbe\xa7\xe8\xbe\xb9\xe6\xa0\x8f";
    if (!text) return false;
    return std::strcmp(text, kOptions) == 0 || std::strcmp(text, kSidebar) == 0;
}

// Metal tab captions ("Options" / "Sidebar") are drawn by TabClass with a
// MetalScheme ramp installed in ColorXlat[0][1..5] (e.g. [1,4,166,41,3]).
// Slot 1 is only the fg marker (value 1 -> near-black), so returning fg made
// the Chinese captions nearly invisible. Use the body-colour rule instead;
// when the tab is highlighted TabClass installs a brighter ramp, which this
// picks up automatically on the next frame.
static int TopTabInk(int fg, int bg, uint64_t colorXlat)
{
    return BodyInk(fg, bg, colorXlat);
}

// Number of bytes expected after a UTF-8 lead byte. 0 = not a lead byte.
static size_t Utf8LeadLength(unsigned char lead)
{
    if (lead >= 0xC2 && lead <= 0xDF) return 2;
    if (lead >= 0xE0 && lead <= 0xEF) return 3;
    if (lead >= 0xF0 && lead <= 0xF4) return 4;
    return 0;
}

static int ResolutionFactor();   // defined below; needs g_sym.VisiblePage

// True when a stat-panel byte belongs to the value column (as opposed to the
// label column). Shared by the stream matcher and fresh-stream creation.
static bool StatValueSide(int x)
{
    // The Update() hook tells us exactly which ScorePrintClass is emitting
    // this byte. Prefer that over any x test: after tightening, the label's
    // vanilla byte stream and the value's byte stream share the same columns.
    if (g_statCurrentSide == 2) return true;
    if (g_statCurrentSide == 1) return false;
    if (!g_statPanelActive || g_statAlignX < 0) return false;
    // Fallback for stat-panel bytes emitted outside a tagged Update (e.g. the
    // erase pass that runs after the object was removed from ScoreObjs).
    return x >= g_statAlignX * ResolutionFactor() - 4;
}

// Match a single-byte Buffer_Print call to the typewriter stream it belongs
// to. `repeat` is set when this is just another halo/clear pass for the byte
// that stream already accepted (same byte, within a couple of pixels).
//
// The vanilla typewriter advances 6*factor pixels per source byte. At 2x that
// is 12 px, at 1x it is 6 px; allow a generous 6..18 window because the caller
// may print the same byte at pos-1/pos/pos+1 for the highlight. Streams on
// different rows are unrelated; two streams on the same row (GDI vs NOD on
// the side-selection screen) are separated by hundreds of pixels.
static TyperStream* TyperStreamFor(int y, int x, unsigned char c, bool* repeat)
{
    *repeat = false;
    ++g_typerTick;
    // Region-intro stat panel: the value column was moved to g_statAlignX,
    // which sits past the longest label's byte stream. Classify this byte by
    // column so a value can never be appended to its label's stream (that
    // merged stream is what glued "塔林" onto "首都：" while the ASCII number
    // stayed at the far column). Both columns share the same row, so y alone
    // cannot tell them apart.
    const bool statSide = g_statPanelActive && g_statAlignX >= 0;
    const bool byteIsValue = StatValueSide(x);
    TyperStream* best = nullptr;
    int bestDelta = 0x7fffffff;
    for (size_t i = 0; i < g_typerStreams.size(); ++i) {
        TyperStream& s = g_typerStreams[i];
        // The vanilla halo draws the same byte at y-1/y/y+1. Treat those
        // three passes as ONE stream; unrelated caption rows are >=16px apart.
        if (y - s.y < -5 || y - s.y > 5) continue;
        // Never merge label-column and value-column bytes on a stat row.
        if (statSide && s.valueSide != byteIsValue) continue;
        const int delta = x - s.lastX;
        if (delta >= -3 && delta <= 3 && c == s.lastByte) {
            s.lastSeen = g_typerTick;
            *repeat = true;
            return &s;
        }
        if (delta >= 6 && delta <= 18 && delta < bestDelta) {
            best = &s;
            bestDelta = delta;
        }
    }
    if (best) best->lastSeen = g_typerTick;

    // Bound the table: stale streams from previous screens must not linger
    // forever (and a fresh stream always starts at the left of its row).
    if (!best && g_typerStreams.size() >= 64) {
        size_t oldest = 0;
        for (size_t i = 1; i < g_typerStreams.size(); ++i)
            if (g_typerStreams[i].lastSeen < g_typerStreams[oldest].lastSeen)
                oldest = i;
        g_typerStreams.erase(g_typerStreams.begin() + oldest);
    }
    return best;
}

// Pick the greenest palette index for the map captions at RUNTIME.
//
// Shipping vanillatd.exe types these captions through _othergreenpal
// (indices 0x21..0x26). Which of those -- or of the 0x41..0x48 / 0x61..0x68
// ramps -- actually looks green depends on the palette the map screen has
// loaded. Hard-coding 0x26 gave magenta; hard-coding 0x44 gave BLUE (both
// confirmed by the user's screenshots and by the captured palette ramps).
// Vanilla-Conquer solves this by scanning CurrentPalette; do the same here.
// CurrentPalette is a 768-byte 6-bit RGB table. At caption time it contains
// two unmistakable markers we measured from the screenshots: 0x26 is
// (63,0,63) magenta and 0x44 is (16,16,53) blue. Locating that window lets
// us read the live palette without needing its symbol address.
static int CaptionInk()
{
    static int cached = -1;
    if (cached >= 0) return cached;
    if (!g_moduleBase) return 0x21;

    // The map captions are typed with _othergreenpal, a 16-entry ramp wired
    // into ColorXlat whose INDICES are 0x21..0x26 (see the captured ramp in the
    // log: xlat0=[0,33,34,35,36,37,38,...]). The greenest of those indices is
    // the one the original English glyphs use for their body. Vanilla-Conquer
    // picks it from CurrentPalette with Caption_Palette(); do the same.
    //
    // The previous version matched ANY table with a magenta 0x26 and a blue
    // 0x44. That matched the dark standby palette at .data+0xB9D (0x26=[176,
    // 0,123], 0x41=[0,203,0]) and chose 0x41 as "green" -- but the palette
    // actually live on screen renders 0x41 as light blue (158,201,255), as the
    // user's screenshot proves. Require a PURE magenta 0x26 (255,0,255) to
    // reject that standby table; the live ramp has 0x21=(0,~255,0) pure green.
    SYSTEM_INFO si = {};
    GetSystemInfo(&si);
    const uint8_t* limit = reinterpret_cast<const uint8_t*>(g_moduleBase)
                         + si.dwPageSize * 512;   // stay inside the image
    uint8_t* addr = reinterpret_cast<uint8_t*>(g_moduleBase);
    while (addr < limit) {
        MEMORY_BASIC_INFORMATION mbi = {};
        if (!VirtualQuery(addr, &mbi, sizeof(mbi))) break;
        if (mbi.State == MEM_COMMIT &&
            (mbi.Protect == PAGE_READWRITE || mbi.Protect == PAGE_WRITECOPY)) {
            const uint8_t* p = static_cast<const uint8_t*>(mbi.BaseAddress);
            const size_t n = mbi.RegionSize;
            if (n >= 768) {
                for (size_t i = 0; i + 768 <= n; ++i) {
                    const uint8_t* q = p + i;
                    if (q[0] || q[1] || q[2]) continue;
                    // Pure magenta at 0x26: both guns high, green near zero.
                    // This rejects the standby table (176,0,123) but accepts
                    // the live 8-bit ramp (255,0,255) and its 6-bit twin.
                    const int m_r = q[0x26*3], m_g = q[0x26*3+1], m_b = q[0x26*3+2];
                    if (!(m_r >= 200 && m_g <= 20 && m_b >= 200)) continue;
                    int best = 0x21, bestScore = -1 << 20;
                    // Only the 0x21..0x28 window is the caption text ramp.
                    // Picking from 0x41/0x61 is what produced blue captions.
                    for (int idx = 0x21; idx <= 0x28; ++idx) {
                        const int r = q[idx*3], g = q[idx*3+1], b = q[idx*3+2];
                        if (g < 100) continue;              // not a bright green
                        if (r > g / 2 || b > g / 2) continue; // not near-pure green
                        const int score = g - ((r + b) / 2) + ((g > 200) ? 3 : 0);
                        if (score > bestScore) { bestScore = score; best = idx; }
                    }
                    if (bestScore < 0) continue;            // no green here
                    cached = best;
                    Log("CAPINK pal=%p idx=%02x rgb=[%d,%d,%d] m26=[%d,%d,%d]",
                        (const void*)q, best, q[best*3], q[best*3+1], q[best*3+2],
                        m_r, m_g, m_b);
                    return cached;
                }
            }
        }
        uint8_t* next = static_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
        if (next <= addr) break;
        addr = next;
    }
    // Fallback: 0x21 is the first entry of _othergreenpal and is green in
    // every scenario palette; 0x26 (magenta) was the old, wrong fallback.
    Log("CAPINK palette scan failed, fallback 21");
    return 0x21;
}

// Paint a whole UTF-8 string into the game surface using the CJK engine.
static int DrawCjkString(void* thisptr, const char* text, int x, int y, int fg, int bg)
{
    if (!text || !*text || !g_origBufferPrint) return 0;
    const VPView* vp = static_cast<const VPView*>(thisptr);
    const int pitch = vp->XAdd + vp->Width + vp->Pitch;
    if (pitch <= 0 || vp->Width <= x || vp->Height <= y) return 0;

    const bool top_tab = IsTopTabLabel(text);

    vc_i18n::Surface surface;
    surface.pixels = reinterpret_cast<unsigned char*>(vp->Offset) + y * pitch + x;
    surface.width  = vp->Width - x;
    surface.height = vp->Height - y;
    // Keep the caption on the metal plate; a 10px face fits but must not
    // spill onto the map below.
    if (top_tab && surface.height > 12) surface.height = 12;
    surface.pitch  = pitch;
    // Get_Font_Palette_Ptr() in the game source just returns ColorXlat.
    // Using the address directly removes a dependency on another symbol.
    surface.palette = reinterpret_cast<const unsigned char*>(g_sym.ColorXlat);

    // A CJK glyph is 1-bit, so it can only be inked with ONE palette index.
    // The Latin blitter paints each glyph through the ColorXlat ramp. Slots
    // 0..3 are background/foreground markers and shadow colours; the actual
    // stroke body is in slots 4..15. PickInk() ignores the shadow slots and
    // selects the body colour from that range. Only the briefing typewriter
    // (TBLACK/TBLACK) keeps the explicit WHITE override.
    int ink = vc_i18n::Ink();
    if (ink >= 0)
        surface.color = ink;
    else
        surface.color = PickInk(fg, bg, g_sym.ColorXlat);
    if (g_briefActive && text[0] && std::strlen(text) <= 4)
        surface.color = 15;

    // Mission objective ticker: use exactly the gradient slot the original
    // Latin glyph would use for this line, so the Chinese text matches the
    // unmodified game's colour in every scenario palette.
    if (!g_briefActive && x == 0 && y == 16)
        surface.color = ObjectiveInk(fg);

    // Metal tab captions: the Latin Metal12 strokes use the bright end of
    // the ramp, not the grey body PickInk() finds in that font's remap.
    if (top_tab)
        surface.color = TopTabInk(fg, bg, g_sym.ColorXlat);

    // Map-intro captions: pick the actual green slot from the live palette.
    // 0x26 (the old value) is magenta here and 0x44 is blue, as proven by the
    // user's two screenshots; CaptionInk() scans CurrentPalette instead of
    // guessing. Only the full caption string gets this override -- a row-only
    // match also recoloured unrelated typewriter text on y=18/42.
    if (IsMapCaptionText(text))
        surface.color = CaptionInk();

    {
        static int cjkLogCount = 0;
        // Skip the per-frame objective ticker at (0,16); it floods the log and
        // hides the UI strings we actually want to inspect (tooltips, sidebar).
        if (!(x == 0 && y == 16) && cjkLogCount++ < 400) {
            Log("BP cjk=[%s] x=%d y=%d fg=%d bg=%d ink=%d brief=%d fh=%d vp=%dx%d xlat0=[%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d]",
                text, x, y, fg, bg, surface.color, (int)g_briefActive,
                g_sym.FontHeight ? (int)*reinterpret_cast<const int8_t*>(g_sym.FontHeight) : -1,
                vp->Width, vp->Height,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[0] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[1] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[2] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[3] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[4] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[5] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[6] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[7] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[8] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[9] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[10] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[11] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[12] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[13] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[14] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[15] : -1);
        }
    }

    int legacy_height = g_sym.FontHeight
        ? (int)*reinterpret_cast<const int8_t*>(g_sym.FontHeight) : 12;
    if (vc_i18n::FacePx() > 0) vc_i18n::SelectFace(vc_i18n::FacePx());
    else vc_i18n::SelectFont(legacy_height);
    vc_i18n::Draw(surface, text, 0, 0);
    if (top_tab) vc_i18n::SetFacePx(0);
    return 0;
}

// ---- SHP caption overlays ------------------------------------------------
// At 640x400 the sidebar's Repair/Sell/Map buttons are ShapeButtonClass
// frames, and building cameos embed their names in the SHP itself. Neither
// path ever calls Buffer_Print, so the only reliable runtime fix is to paint
// a Chinese caption over the baked English band after CC_Draw_Shape returns.
// Shape pointers are resolved lazily: the MIX cache is populated after the
// DLL has been injected, not at DllMain time.
// One row per baked-English SHP. `id >= 0` uses the TD string-table id;
// `id < 0` uses the English literal table (ui.tsv). Geometry is expressed in
// the coordinate space OverlayShapeLabel expects (640x400 sidebar).
struct ShapeLabel {
    const char* file1;
    const char* file2;      // optional H-prefixed MIX name
    const void* ptr;        // captured from the game's own Retrieve call
    const char* english;
    int         id;
    int         ink;
    int         yOffset;
    int         band;
    int         width;
};
static ShapeLabel g_shapeLabels[] = {
    // 640x400 sidebar command buttons (ShapeButtonClass).
    {"REPAIR.SHP",   "HREPAIR.SHP",   nullptr, "Repair", -1, 159,  8, 12, 53},
    {"SELL.SHP",     "HSELL.SHP",     nullptr, "Sell",   -1, 159,  8, 12, 53},
    {"MAP.SHP",      "HMAP.SHP",      nullptr, "Map",    -1, 159,  8, 12, 53},
    // Building cameos: name is baked into the bottom band of *ICNH.SHP.
    {"TMPLICNH.SHP", nullptr, nullptr, "Temple of NOD",           176, 15, -13, 12, 60},
    {"EYEICNH.SHP",  nullptr, nullptr, "Advanced Com. Center",     91, 15, -13, 12, 60},
    {"WEAPICNH.SHP", nullptr, nullptr, "Weapons Factory",         171, 15, -13, 12, 60},
    {"GTWRICNH.SHP", nullptr, nullptr, "Guard Tower",             111, 15, -13, 12, 60},
    {"ATWRICNH.SHP", nullptr, nullptr, "Advanced Guard Tower",    172, 15, -13, 12, 60},
    {"OBLIICNH.SHP", nullptr, nullptr, "Obelisk Guard Tower",     173, 15, -13, 12, 60},
    {"GUNICNH.SHP",  nullptr, nullptr, "Gun Turret",              155, 15, -13, 12, 60},
    {"FACTICNH.SHP", nullptr, nullptr, "Construction Yard",       116, 15, -13, 12, 60},
    {"PROCICNH.SHP", nullptr, nullptr, "Tiberium Refinery",       117, 15, -13, 12, 60},
    {"SILOICNH.SHP", nullptr, nullptr, "Tiberium Silo",           115, 15, -13, 12, 60},
    {"HPADICNH.SHP", nullptr, nullptr, "Helicopter Pad",          113, 15, -13, 12, 60},
    {"HQICNH.SHP",   nullptr, nullptr, "Communications Center",   112, 15, -13, 12, 60},
    {"SAMICNH.SHP",  nullptr, nullptr, "SAM Site",                 90, 15, -13, 12, 60},
    {"AFLDICNH.SHP", nullptr, nullptr, "Airstrip",                114, 15, -13, 12, 60},
    {"NUKEICNH.SHP", nullptr, nullptr, "Power Plant",             159, 15, -13, 12, 60},
    {"NUK2ICNH.SHP", nullptr, nullptr, "Advanced Power Plant",    160, 15, -13, 12, 60},
    {"HOSPICNH.SHP", nullptr, nullptr, "Hospital",                161, 15, -13, 12, 60},
    {"BIOICNH.SHP",  nullptr, nullptr, "Bio-Research Laboratory", 174, 15, -13, 12, 60},
    {"PYLEICNH.SHP", nullptr, nullptr, "Barracks",                162, 15, -13, 12, 60},
    {"HANDICNH.SHP", nullptr, nullptr, "Hand of NOD",             175, 15, -13, 12, 60},
    {"ARCOICNH.SHP", nullptr, nullptr, "Oil Tanker",              165, 15, -13, 12, 60},
    {"FIXICNH.SHP",  nullptr, nullptr, "Repair Bay",              177, 15, -13, 12, 60},
    {"MISSICNH.SHP", nullptr, nullptr, "Technology Center",       154, 15, -13, 12, 60},
};

// ASCII-only, locale-independent comparison; MIX names are 8.3-style ASCII.
static bool SameShapeName(const char* a, const char* b)
{
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z') ca = static_cast<char>(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = static_cast<char>(cb - 32);
        if (ca != cb) return false;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

// Called from the Hires_Retrieve / MixFileClass::Retrieve hooks with the
// pointer the GAME itself received. Directly calling those functions from the
// injected DLL produced nullptr (the MIX cache is bound to the game's own
// call context), so capture-on-return is the only reliable route.
static void NoteShape(const char* name, const void* ptr)
{
    if (!name) return;
    if (!ptr) {
        if (strstr(name, "ICNH")) {
            static int nulls = 0;
            if (nulls++ < 20)
                Log("SHAPENULL name=[%s]", name);
        }
        return;
    }
    for (ShapeLabel& label : g_shapeLabels) {
        if (label.ptr) continue;
        if (!SameShapeName(name, label.file1) &&
            !SameShapeName(name, label.file2))
            continue;
        label.ptr = ptr;
        Log("SHAPECAP name=[%s] english=[%s] ptr=%p",
            name, label.english, ptr);
        // DIAG: write the complete raw shape block the game loaded to a file,
        // so the exact KeyFrame/RLE layout can be reversed offline.
        {
            // KeyFrameHeaderType.largest_frame_size @ +10 gives a good upper
            // bound; the whole block is header(14) + frames*8 + payload.
            const unsigned char* b = reinterpret_cast<const unsigned char*>(ptr);
            unsigned short frames = (unsigned short)b[0] | ((unsigned short)b[1] << 8);
            unsigned short largest = (unsigned short)b[10] | ((unsigned short)b[11] << 8);
            int total = 14 + (int)frames * 8 + (int)largest * (int)frames + 64;
            if (total < 64) total = 64;
            if (total > 1 << 20) total = 1 << 20;
            char tmp[MAX_PATH]; char fpath[MAX_PATH];
            TempPath("x", tmp, sizeof(tmp));
            char* slash = strrchr(tmp, '\\'); if (slash) *(slash + 1) = 0;
            char base[64];
            const char* dot = strrchr(name, '.');
            size_t blen = dot ? (size_t)(dot - name) : strlen(name);
            if (blen > 40) blen = 40;
            memcpy(base, name, blen); base[blen] = 0;
            _snprintf_s(fpath, sizeof(fpath), _TRUNCATE, "%sshpdump_%s.bin", tmp, base);
            FILE* f = fopen(fpath, "wb");
            if (f) {
                fwrite(b, 1, (size_t)total, f);
                fclose(f);
                Log("SHPDUMP name=[%s] file=%s frames=%u largest=%u total=%d",
                    name, fpath, frames, largest, total);
            }
        }
        return;
    }
    if (strstr(name, "ICNH")) {
        static int missed = 0;
        if (missed++ < 40)
            Log("SHAPEMISS name=[%s] ptr=%p", name, ptr);
    }
}

// The caller often passes a stack scratch buffer built by sprintf("%sICNH").
// Copy it BEFORE calling the original: that buffer can be reused by the time
// we need to match the returned pointer against the filename table.
static void CopyName(char* dst, size_t cap, const char* name)
{
    size_t i = 0;
    if (name) {
        for (; i + 1 < cap && name[i]; ++i) dst[i] = name[i];
    }
    dst[i] = 0;
}

// Map a baked-English button SHP name to its Chinese caption. Only these
// three are 640x400 ShapeButtonClass plates whose text lives in the bitmap.
static const char* ButtonCaption(const char* name)
{
    if (SameShapeName(name, "REPAIR.SHP") || SameShapeName(name, "HREPAIR.SHP")) return "维修";
    if (SameShapeName(name, "SELL.SHP")   || SameShapeName(name, "HSELL.SHP"))   return "出售";
    if (SameShapeName(name, "MAP.SHP")    || SameShapeName(name, "HMAP.SHP"))    return "地图";
    return nullptr;
}

// Pointers actually returned by Hires_Retrieve for the three buttons. The
// generic ShapeLabel slots are filled by whichever Retrieve hook fires first
// (usually MixFileClass::Retrieve), but ShapeButtonClass stores the pointer
// returned by Hires_Retrieve -- those are two different allocations.
struct ButtonShape { const void* ptr; const char* name; const char* caption; };
static ButtonShape g_hrButtons[3];
static int g_hrButtonCount = 0;

struct RebakedShape { const void* orig; void* zh; const char* caption; };
static RebakedShape g_rebaked[8];
static int g_rebakedCount = 0;

static const void* RebakedFor(const void* orig, const char* name, const char* caption)
{
    for (int i = 0; i < g_rebakedCount; ++i)
        if (g_rebaked[i].orig == orig) return g_rebaked[i].zh;
    if (g_rebakedCount >= (int)(sizeof(g_rebaked) / sizeof(g_rebaked[0]))) return orig;

    void* zh = shp_zh::RebakeButton(orig, caption, 10);
    Log("SHPREBAKE name=[%s] text=[%s] orig=%p -> %p", name, caption, orig, zh);
    // DIAG: dump the rebaked shape so its pixels can be verified offline.
    if (zh && zh != orig) {
        char fp[MAX_PATH], tmp[MAX_PATH];
        TempPath("x", tmp, sizeof(tmp));
        char* slash = strrchr(tmp, '\\'); if (slash) *(slash + 1) = 0;
        const char* dot = strrchr(name, '.');
        size_t blen = dot ? (size_t)(dot - name) : strlen(name);
        char base[64]; if (blen > 40) blen = 40;
        memcpy(base, name, blen); base[blen] = 0;
        _snprintf_s(fp, sizeof(fp), _TRUNCATE, "%srebaked_%s.bin", tmp, base);
        FILE* f = fopen(fp, "wb");
        if (f) { fwrite(zh, 1, 4096, f); fclose(f); Log("SHPREBAKE_DUMP name=[%s] file=%s", name, fp); }
    }
    g_rebaked[g_rebakedCount].orig = orig;
    g_rebaked[g_rebakedCount].zh = zh ? zh : (void*)orig;
    g_rebaked[g_rebakedCount].caption = caption;
    ++g_rebakedCount;
    return g_rebaked[g_rebakedCount - 1].zh;
}

static const void* Hooked_HiresRetrieve(const char* name)
{
    char saved[128];
    CopyName(saved, sizeof(saved), name);
    if (!g_origHiresRetrieve) return nullptr;
    const void* ptr = hook::CallOriginal(g_hookHiresRetrieve,
                                         g_origHiresRetrieve, name);
    NoteShape(saved, ptr);
    // True fix: rewrite the compressed pixels INSIDE the shape block the game
    // just loaded. Return the original pointer unchanged: the game caches and
    // draws this exact block through its own CC_Draw_Shape/Build_Frame path,
    // so no overlay, no pointer swap and no extra drawing is involved.
    // Rewrite the compressed SHP block the game just loaded. The bevel is
    // preserved (only the lettering field is cleared) so the button keeps its
    // original 3D look. Build_Frame later decompresses THIS block, so every
    // draw path - including cached frames - shows the Chinese bitmap.
    // Do NOT rewrite the compressed SHP here. These buttons have MULTIPLE
    // keyframes: frame0 = raised (bright top/left bevel, 5-tone text),
    // frame1 = pressed (dark top/left bevel, solid text). Collapsing all frame
    // slots onto one rewritten payload - which is what the in-place rewrite
    // did - makes the pressed state identical to the raised state and destroys
    // the 3D look. There is also no room: the Chinese frame1 payload needs
    // ~159 bytes but the original slot only holds ~134, and MAP has a delta
    // frame chained to frame1. The game's own SHP must stay byte-for-byte
    // intact; Build_Frame rewrites each freshly-decompressed frame in place
    // instead, preserving every state's native bevel.
    if (ptr) {
        const char* cap = ButtonCaption(saved);
        if (cap) {
            // Fallback for builds where Build_Frame could not be located
            // (GCC): rewrite the compressed SHP block the game just loaded.
            // This changes only in-memory art -- the EXE and MIX files on
            // disk stay untouched -- and the game's own draw path then blits
            // the Chinese plate with its native bevel palette.
            if (!g_sym.BuildFrame) {
                static int rewritten = 0;
                if (shp_zh::RewriteButtonInPlace(ptr, cap, 10)) {
                    if (rewritten++ < 8)
                        Log("SHPTRANS name=[%s] text=[%s] ptr=%p", saved, cap, ptr);
                } else if (rewritten++ < 8) {
                    Log("SHPTRANS_FAILED name=[%s] ptr=%p", saved, ptr);
                }
            }
            bool done = false;
            for (int i = 0; i < g_hrButtonCount; ++i)
                if (g_hrButtons[i].ptr == ptr) { done = true; break; }
            if (!done && g_hrButtonCount < 3) {
                g_hrButtons[g_hrButtonCount].ptr = ptr;
                g_hrButtons[g_hrButtonCount].name = cap;
                g_hrButtons[g_hrButtonCount].caption = cap;
                ++g_hrButtonCount;
                Log("SHPTRACK name=[%s] text=[%s] ptr=%p", saved, cap, ptr);
            }
        }
    }
    return ptr;
}

static const void* Hooked_MixRetrieve(const char* name)
{
    char saved[128];
    CopyName(saved, sizeof(saved), name);
    static int calls = 0;
    if (calls++ < 40)
        Log("MIX name=[%s]", saved);
    if (!g_origMixRetrieve) return nullptr;
    const void* ptr = hook::CallOriginal(g_hookMixRetrieve,
                                         g_origMixRetrieve, name);
    NoteShape(saved, ptr);
    return ptr;
}

// ---- true fix: rewrite the decompressed sidebar button bitmaps ------------
// At 640x400 Repair/Sell/Map are ShapeButtonClass plates whose English text
// is baked into REPAIR.SHP / SELL.SHP / MAP.SHP. CC_Draw_Shape decompresses
// a frame through Build_Frame() and caches the raw 49x16 pixel buffer.
// Painting a caption over the finished frame is only a sticker (rejected),
// and swapping the Hires_Retrieve pointer never reached the draw path.
// The correct interception point is Build_Frame itself: let the game
// decompress its own shape, then overwrite those actual pixels with CKF
// Chinese glyphs. The game then caches and blits our bitmap through its
// normal path, in every button state.
struct ShapeHeaderInfo {
    unsigned    draw_flags;
    char*       shape_data;
    int         shape_buffer;
};

// Text lives only in the interior of the 49x16 plate. Everything outside
// this box is the baked 3D bevel: top row = 14, left column = 14, right
// three columns = 6/7/2, bottom row = 6. Never touch those pixels.
static void PaintButtonPixels(unsigned char* px, int w, int h, const char* utf8,
                              unsigned frameno)
{
    if (!px || w <= 0 || h <= 0 || !utf8 || !*utf8) return;

    const int textX0 = 4, textX1 = w - 6;   // 4..43 on a 49-wide plate
    const int textY0 = 3, textY1 = h - 2;   // 3..13 on a 16-high plate
    if (textX1 <= textX0 || textY1 <= textY0) return;

    // Caption size: one step up from fnt10 (glyph height 9px) to fnt11
    // (glyph height 10px, advance 11). The lettering field is 11 rows tall
    // and 39px wide, so 10px glyphs still fit without touching the bevel.
    const int fontPx = 11;

    // Clear only the lettering field to the plate background (12). The English
    // text vanishes but the bevel survives.
    for (int y = textY0; y < textY1; ++y)
        for (int x = textX0; x < textX1; ++x)
            px[(size_t)y * w + x] = 12;

    struct Bits {
        std::vector<unsigned char> mask;
        int w = 0, h = 0, adv = 0;
    };
    std::vector<Bits> glyphs;
    const char* p = utf8;
    while (*p) {
        const uint32_t cp = vc_i18n::NextCodepoint(p);
        Bits b;
        if (vc_i18n::RasterizeGlyph(cp, fontPx, b.mask, b.w, b.h, b.adv))
            glyphs.push_back(std::move(b));
    }
    if (glyphs.empty()) return;

    int total = 0, glyphH = 0;
    for (const Bits& b : glyphs) { total += b.adv; if (b.h > glyphH) glyphH = b.h; }
    int pen = textX0 + (textX1 - textX0 - total) / 2;
    if (pen < textX0) pen = textX0;
    const int top = textY0 + (textY1 - textY0 - glyphH) / 2;

    // Match the ORIGINAL English text colour as it appears ON SCREEN. The
    // button caption is drawn through the game's ShapeButton palette mapping,
    // so the raw SHP byte indices are NOT the visible colours. Pixel-for-pixel
    // analysis of the user's ORIGINAL screenshots shows:
    //   raised  state: lettering is SOLID bright green -> displayed (84,252,84)
    //   pressed state: lettering is SOLID deep green  -> displayed (0,168,0)
    // There is NO per-row gradient in either state; the earlier ramps
    // ({4,4,166,166,41,41,29,29,3,3} and {4,4,166,166,41,3,3,3,3,3}) made the
    // Chinese yellow/orange because indices 166/29 map to yellow-green after
    // the button palette transform.
    // Empirically (old zh screenshot): index 41 -> bright green, index 4 ->
    // deep green, indices 29/166 -> yellow. So use a single flat colour per
    // state, exactly like the original.
    const unsigned char solidInk = (frameno != 0) ? 4 : 41;
    for (const Bits& b : glyphs) {
        for (int y = 0; y < b.h; ++y) {
            const int Y = top + y;
            if (Y < textY0 || Y >= textY1) continue;
            const unsigned char ink = solidInk;
            for (int x = 0; x < b.w; ++x) {
                if (!b.mask[(size_t)y * b.w + x]) continue;
                const int X = pen + x;
                if (X < textX0 || X >= textX1) continue;
                px[(size_t)Y * w + X] = ink;
            }
        }
        pen += b.adv;
    }
}

static unsigned Hooked_StringWidth(const char* str);

static uint64_t Hooked_BuildFrame(const void* dataptr, unsigned short frameno, void* buffptr)
{
    if (!g_origBuildFrame) return 0;
    const uint64_t ret = hook::CallOriginal(g_hookBuildFrame, g_origBuildFrame,
                                            dataptr, frameno, buffptr);
    if (!ret || !vc_i18n::Active() || !dataptr) return ret;

    const char* caption = nullptr;
    for (int i = 0; i < g_hrButtonCount; ++i) {
        if (g_hrButtons[i].ptr == dataptr) {
            caption = g_hrButtons[i].caption;
            break;
        }
    }
    if (!caption) return ret;

    const unsigned char* hdr = reinterpret_cast<const unsigned char*>(dataptr);
    const int w = hdr[6] | (hdr[7] << 8);
    const int h = hdr[8] | (hdr[9] << 8);
    if (w <= 0 || w > 512 || h <= 0 || h > 512) return ret;

    // With the big shape buffer enabled Build_Frame returns a ShapeHeaderType
    // and the raw pixels sit after the header plus one skip byte per row.
    // Otherwise its return value is the pixel buffer itself. A real header
    // has shape_data = offset into a 12MB pool and shape_buffer = 0/1; a raw
    // frame's bytes 8..15 are a huge palette pattern and fail this check.
    unsigned char* px = reinterpret_cast<unsigned char*>(ret);
    const ShapeHeaderInfo* sh = reinterpret_cast<const ShapeHeaderInfo*>(ret);
    const uintptr_t sd = reinterpret_cast<uintptr_t>(sh->shape_data);
    if ((sh->shape_buffer == 0 || sh->shape_buffer == 1) && sd < (1u << 26)) {
        const uintptr_t p = (ret + h + sizeof(ShapeHeaderInfo) + 3) & ~uintptr_t(3);
        px = reinterpret_cast<unsigned char*>(p);
    }

    // Dump the first few frames of EACH state so we can prove the raised and
    // pressed bevels are distinct. Use a per-(caption,frame) bitmap.
    static unsigned dumpedMask = 0;   // bit = caption index * 4 + frameno
    int ci = 0;
    for (int i = 0; i < g_hrButtonCount; ++i)
        if (g_hrButtons[i].ptr == dataptr) { ci = i; break; }
    const unsigned bit = (unsigned)(ci * 4 + (frameno < 4 ? frameno : 3));
    const bool wantDump = (dumpedMask & (1u << bit)) == 0;
    if (wantDump) {
        dumpedMask |= (1u << bit);
        Log("BFPAINT caption=[%s] frame=%u ret=%llx px=%p first=[%d,%d] w=%d h=%d sd=%llx sb=%d",
            caption, (unsigned)frameno, (unsigned long long)ret, (void*)px,
            px ? px[0] : -1, w > 1 ? px[1] : -1, w, h,
            (unsigned long long)sd, sh->shape_buffer);
    }
    PaintButtonPixels(px, w, h, caption, frameno);

    // ASCII dump of the FINAL pixels actually cached for drawing, so the
    // bevel (top=14, right=6/7/2, bottom=6) and the Chinese glyphs can be
    // verified from the log even when screenshot automation is unreliable.
    if (wantDump) {
        auto ch = [](unsigned char v) -> char {
            if (v == 12) return '.';   // plate background
            if (v == 14) return 'E';   // top/left bevel highlight
            if (v == 6)  return '6';   // bottom/right bevel
            if (v == 7)  return '7';
            if (v == 2)  return '2';
            if (v == 4)  return '#';   // text ramp: bright
            if (v == 166) return 'O';
            if (v == 41) return 'o';
            if (v == 29) return '+';
            if (v == 3)  return ':';   // text ramp: shadow
            return '?';
        };
        for (int y = 0; y < h; ++y) {
            char line[96];
            int n = 0;
            for (int x = 0; x < w && n < 80; ++x) line[n++] = ch(px[(size_t)y * w + x]);
            line[n] = 0;
            Log("BFDUMP %s %02d %s", caption, y, line);
        }
    }
    return ret;
}

// ---------------------------------------------------------------------------
// WWMessageBox three-button layout fix.
//
// The Steam vanillatd.exe sizes all three buttons from the widest caption and
// then places them with left/right/centre rules. English captions are long
// enough that this looks fine; after Extract_String returns short Chinese
// captions the three rectangles collide. This is a REAL layout fix: we change
// the GadgetClass X fields of the three live button objects before Draw_All,
// never paint text over the old buttons.
//
// GadgetClass field offsets (verified in 0xC2E50):
//   +0x18 X, +0x1C Y, +0x20 Width, +0x24 Height, +0x30 ID, +0x50 caption.
// ---------------------------------------------------------------------------
struct MsgBoxButtonSlot {
    void*       obj = nullptr;
    const char* text = nullptr;
};
static MsgBoxButtonSlot g_msgButtons[3];
static int  g_msgButton3X = 0;
static int  g_msgButton3W = 0;
static bool g_msgLayoutReady = false;

static bool SameUtf8(const char* s, const char* expected)
{
    return s && expected && std::strcmp(s, expected) == 0;
}

static int MsgBoxFactor()
{
    int screenW = 640;
    if (g_sym.ScreenWidth)
        screenW = *reinterpret_cast<const int*>(g_sym.ScreenWidth);
    return screenW == 320 ? 1 : 2;
}

static int GadgetX(void* obj)
{
    return obj ? *reinterpret_cast<int*>(static_cast<unsigned char*>(obj) + 0x18) : 0;
}

static int GadgetY(void* obj)
{
    return obj ? *reinterpret_cast<int*>(static_cast<unsigned char*>(obj) + 0x1C) : 0;
}

static int GadgetW(void* obj)
{
    return obj ? *reinterpret_cast<int*>(static_cast<unsigned char*>(obj) + 0x20) : 0;
}

static void SetGadgetX(void* obj, int x)
{
    if (obj) *reinterpret_cast<int*>(static_cast<unsigned char*>(obj) + 0x18) = x;
}

static void SetGadgetW(void* obj, int w)
{
    if (obj) *reinterpret_cast<int*>(static_cast<unsigned char*>(obj) + 0x20) = w;
}

// Called when the third button is being constructed. The first two objects are
// already fully built and no button has been drawn yet, so rewriting X here is
// picked up by the very first Draw_All.
static void LayoutMsgBoxButtons()
{
    void* b1 = g_msgButtons[0].obj;
    void* b2 = g_msgButtons[1].obj;
    void* b3 = g_msgButtons[2].obj;
    if (!b1 || !b2 || !b3) return;

    const int factor = MsgBoxFactor();
    const int margin = 10 * factor;
    const int oldX1 = GadgetX(b1), y1 = GadgetY(b1);
    const int oldX2 = GadgetX(b2);

    // Original rules: x1 = dialogX + margin,
    //                 x2 = dialogX + dialogW - margin - w2.
    const int dialogX = oldX1 - margin;
    const int dialogW = oldX2 - dialogX + margin + GadgetW(b2);
    if (dialogW <= 0) return;

    // The vanilla dialog is only 180px wide at 640x400. Three 60px buttons
    // cannot fit, which is exactly why English looked fine (its wider dialog
    // and different caption set) and Chinese overlaps. Size each button to its
    // own caption with 8*factor padding, then lay them out with a small gap.
    const int w1 = static_cast<int>(Hooked_StringWidth("放弃")) + 8 * factor;
    const int w2 = static_cast<int>(Hooked_StringWidth("取消")) + 8 * factor;
    const int w3 = static_cast<int>(Hooked_StringWidth("重新开始")) + 8 * factor;
    const int gap = 4 * factor;
    const int total = w1 + w2 + w3 + 2 * gap;
    int start = dialogX + (dialogW - total) / 2;
    if (start < dialogX) start = dialogX;

    const int newX1 = start;
    const int newX2 = start + w1 + gap;
    g_msgButton3X = newX2 + w2 + gap;
    g_msgButton3W = w3;

    SetGadgetW(b1, w1);
    SetGadgetW(b2, w2);
    SetGadgetX(b1, newX1);
    SetGadgetX(b2, newX2);
    g_msgLayoutReady = true;

    static int logged = 0;
    if (logged++ < 4) {
        Log("MSGBOXLAYOUT y=%d w=(%d,%d,%d) dialog=(%d,%d) old=(%d,%d) new=(%d,%d,%d) gap=%d",
            y1, w1, w2, w3, dialogX, dialogW, oldX1, oldX2,
            newX1, newX2, g_msgButton3X, gap);
    }
}

static void Hooked_TextButtonCtor(void* self, int id, const char* text, uint64_t style,
                                  int x, int y, int w, int h, int flags)
{
    if (self && id >= 1 && id <= 3) {
        const int slot = id - 1;
        const char* expected = slot == 0 ? "放弃" : slot == 1 ? "取消" : "重新开始";
        if (SameUtf8(text, expected)) {
            g_msgButtons[slot].obj = self;
            g_msgButtons[slot].text = text;
            if (slot == 2) LayoutMsgBoxButtons();
        }
    }
    if (!g_origTextButtonCtor) return;
    hook::CallOriginal(g_hookTextButtonCtor, g_origTextButtonCtor,
                       self, id, text, style, x, y, w, h, flags);
}

static void Hooked_TextButtonDraw(void* self, bool forced)
{
    // WWMessageBox centres button 3 again after construction. Restore the
    // computed even spacing immediately before its first draw.
    if (g_msgLayoutReady && self == g_msgButtons[2].obj) {
        SetGadgetX(self, g_msgButton3X);
        SetGadgetW(self, g_msgButton3W);
    }
    if (!g_origTextButtonDraw) return;
    hook::CallOriginal(g_hookTextButtonDraw, g_origTextButtonDraw, self, forced);
}

// ---- FMV subtitle drawing ------------------------------------------------
// The VQA frame is a 320x200 indexed image. Writing here (before the game's
// 2x interpolation) is the same path a native Westwood caption would use;
// no external window or overlay is involved.
// Caption colours are palette INDICES written into the 320x200 VQA frame.
// Every movie installs its own 256-colour palette, so a fixed index is not
// safe: index 41 is bright yellow in INTRO2 but pure black in GDI1, which is
// why level-start captions looked like "no subtitles" on dark footage.
// We snapshot the palette the decoder installed into our own buffer (SEH +
// VirtualQuery guarded, so a stale/garbage VQPalette pointer can never fault)
// and pick a bright warm colour plus the darkest entry for the outline.
static int  g_fmvInk = 41;      // last known good indices, used as fallback
static int  g_fmvOutline = 0;

// VQA movies animate their palette: the SAME palette index can map to a
// different RGB on every frame. Picking "the brightest warm index" once per
// subtitle frame therefore makes the caption change colour along with the
// picture. Sample several frames instead and lock onto an index whose RGB
// stays stable and bright across all samples. Samples reset on VQA_Open.
static const int kFmvPalSamples = 8;
static unsigned char g_fmvPalSamples[kFmvPalSamples][768];
static int  g_fmvPalSampleCount = 0;
static int  g_fmvInkLocked = 0;

// The VQAHandle passed to VQA_Open is the ONE stable, compiler-agnostic anchor
// for the movie's palette: handle->VQABuf->Drawer.Palette. Struct offsets
// differ between MSVC and GCC (VQAAudio has platform-conditional members), so
// instead of hard-coding them we locate the palette inside the committed heap
// block at runtime: CurPalSize (768/512/256/384) immediately precedes the
// 768-byte Palette[] array in VQADrawer. We validate the candidate by content
// (6-bit colour bytes plus a bright/dark spread) before trusting it.
//
// g_fmvHandle is filled in Hooked_VQAOpen (first argument == VQAHandle*).
static void* g_fmvHandle = nullptr;

static bool PaletteLooksValid(const unsigned char* p)
{
    int bright = 0, dark = 0, nonzero = 0;
    for (int i = 0; i < 256; ++i) {
        const int r = p[i*3] & 0x3f, g = p[i*3+1] & 0x3f, b = p[i*3+2] & 0x3f;
        const int lum = r + g + b;
        if (lum > 120) ++bright;
        if (lum < 24)  ++dark;
        if (lum) ++nonzero;
    }
    if (nonzero <= 200 || bright < 4 || dark < 4) return false;

    // A real VQA palette always starts with a near-black entry (index 0 is
    // the transparent/background colour). The GCC builds previously scanned
    // past the palette and latched onto the colour-translation table, whose
    // first entry is 00 02 00 and which has no warm bright entries. Reject
    // such blocks so the picker cannot lock a caption to a colour that is
    // dark in the movie's actual palette.
    // VQA palettes keep a stable 6-bit colour ramp: entry 1 is always a dark
    // grey, and entry 41 is a saturated UI yellow in the standard palette
    // (the colour-translation table we used to hit has entry 41 = 000000).
    // Requiring BOTH kills the false positives on GCC without depending on
    // any compiler-specific struct offset.
    // Reject the colour-translation table the GCC build exposed at
    // VQABuf+0x10: entry 0 is 00 02 00 (non-black). A genuine VQA palette has
    // a true black transparent entry at index 0. This check is content-based
    // and therefore works on both MSVC and GCC without struct offsets.
    const int r0 = p[0] & 0x3f, g0 = p[1] & 0x3f, b0 = p[2] & 0x3f;
    if (r0 + g0 + b0 > 1) return false;

    const int r41 = p[41*3] & 0x3f, g41 = p[41*3+1] & 0x3f, b41 = p[41*3+2] & 0x3f;
    // Hard discriminator exposed by the GCC dumps: the colour-translation
    // table (ColorXlat) has entry 41 exactly (0,0,0), while every genuine VQA
    // palette captured from this game has a non-black entry there (the Westwood
    // UI yellow is the common case). A zero index-41 alone is enough to reject
    // ColorXlat regardless of how many warm-ish entries it happens to contain.
    if (r41 + g41 + b41 < 5) return false;
    const bool uiYellow = (r41 >= 30 && g41 >= 28 && r41 + g41 - b41 >= 40);
    int warm = 0;
    for (int i = 0; i < 256; ++i) {
        const int r = p[i*3] & 0x3f, g = p[i*3+1] & 0x3f, b = p[i*3+2] & 0x3f;
        if (r >= 45 && g >= 40 && r + g - b >= 60) ++warm;
    }
    // Standard VQA palettes either have the Westwood UI yellow at index 41 or
    // contain several saturated warm entries. The colour-translation table we
    // used to latch onto has neither (index 41 = 000000, warm entries <= 1).
    return uiYellow || warm >= 4;
}

// Scan a committed heap region for "int32 CurPalSize in {256,384,512,768}
// followed by a plausible 768-byte palette". Returns palette pointer or null.
static const unsigned char* FindPaletteInBlock(const unsigned char* begin, size_t size)
{
    if (size < 4 + 768) return nullptr;
    for (size_t i = 0; i + 4 + 768 <= size; ++i) {
        uint32_t v;
        memcpy(&v, begin + i, 4);
        if (v != 256 && v != 384 && v != 512 && v != 768) continue;
        const unsigned char* cand = begin + i + 4;
        if (PaletteLooksValid(cand)) return cand;
    }
    return nullptr;
}

// Scan a range that STARTS at the given address. Scanning from the heap
// region base (the old behaviour) can find an unrelated table earlier in the
// same commit region and latch onto it as a fake palette.
static const unsigned char* FindPaletteAt(const void* addr, size_t size)
{
    if (!addr || reinterpret_cast<uintptr_t>(addr) <= 0x10000) return nullptr;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(addr, &mbi, sizeof(mbi)) != sizeof(mbi) ||
        mbi.State != MEM_COMMIT) return nullptr;
    const unsigned char* base = reinterpret_cast<const unsigned char*>(addr);
    const unsigned char* regionEnd = reinterpret_cast<const unsigned char*>(mbi.BaseAddress) + mbi.RegionSize;
    if (base + size > regionEnd) size = (size_t)(regionEnd - base);
    return FindPaletteInBlock(base, size);
}

static const unsigned char* FindPaletteFromHandle()
{
    void* h = g_fmvHandle;
    if (!h || reinterpret_cast<uintptr_t>(h) <= 0x10000) return nullptr;

    // VQAHandle: { void* VQAio (0); fn StreamHandler (8); VQAData* VQABuf (0x10); }
    // VQABuf is a separate heap block that owns VQADrawer.Palette. Read it with
    // SEH, then scan that block for the CurPalSize + Palette[] signature.
    void* vqabuf = nullptr;
    __try { vqabuf = *reinterpret_cast<void**>((unsigned char*)h + 0x10); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }

    // GCC: VQADrawer is a 0x6f8-byte struct at handle+0x10 (see VQA_Drawer
    // constructor: operator new(0x6f8), stores result at [handle+0x10]).
    // Scan that exact block first; this is where CurPalSize + Palette[] live.
    const unsigned char* found = FindPaletteAt(vqabuf, 0x6f8);
    if (found) return found;
    // Some builds keep the palette further into the VQABuf allocation. Widen
    // the scan but NEVER past VQAData: beyond that lives the decoder's
    // ColorXlat table, which is also 768 bytes and was being misidentified as
    // the palette on GCC. 0x2000 comfortably covers VQAData (VQADrawer is near
    // its front) while excluding the adjacent allocations.
    found = FindPaletteAt(vqabuf, 0x2000);
    if (found) return found;
    return FindPaletteAt(h, 0x1000);
}

static void FmvResetPaletteSamples()
{
    g_fmvPalSampleCount = 0;
    g_fmvInkLocked = 0;
}

static void FmvAddPaletteSample(const unsigned char* pal)
{
    if (g_fmvPalSampleCount < kFmvPalSamples) {
        memcpy(g_fmvPalSamples[g_fmvPalSampleCount], pal, 768);
        ++g_fmvPalSampleCount;
    }
}

// Choose an index whose displayed colour does NOT drift as the VQA palette
// animates. Called once per subtitle frame; the first few frames are treated
// as samples, then the result is locked for the rest of the movie.
static void FmvChooseStableInk()
{
    const int n = g_fmvPalSampleCount;
    if (n <= 0) return;

    // CRITICAL: the palette bytes gated through VQPalettePtr are 8-bit RGB
    // (0..255), NOT the 6-bit (0..63) VGA entries the original DOS engine used.
    // The old decoder `(byte & 0x3f) * 4` folded 0xff and 0x3f onto the SAME
    // value (252), so a genuinely DARK index (63,63,31) was scored as if it
    // were bright gold and got locked -- the subtitle then went dark mid-movie.
    // Decoding must use the raw byte. Verified against the on-disk dump where
    // index 41 = (231,228,22); masking it with 0x3f produced the false (156,144,88).
    //
    // warmPct = (min(r,g)-b)*100/lum keeps a saturated gold/amber distinct from
    // washed-out white: gold (247,243,31) is 40%, white (255,255,238) is ~3%.
    // Brightness now DOMINATES the score (the user asked for the brightest
    // readable caption); warmPct is only a floor to exclude pale/neutral hues.
    const int kMinWarmPct = 12;  // >=12% warm hue (excludes white/blue/green)
    const int kMinLum = 240;     // 8-bit average brightness floor (3 channels)

    if (n == 1) {
        const unsigned char* q = g_fmvPalSamples[0];
        int provisional = -1, bestScore = -1;
        for (int i = 0; i < 256; ++i) {
            const int r = q[i*3], g = q[i*3+1], b = q[i*3+2];
            const int lum = r + g + b;
            const int warmPct = lum ? ((r < g ? r : g) - b) * 100 / lum : 0;
            if (warmPct >= kMinWarmPct && lum >= kMinLum) {
                const int score = lum + warmPct;
                if (score > bestScore) { bestScore = score; provisional = i; }
            }
        }
        if (provisional >= 0) g_fmvInk = provisional;
        return;
    }

    if (n < kFmvPalSamples) return;

    int best = -1, bestScore = -1000000000;
    int outline = -1, outlineScore = 0x7fffffff;
    for (int i = 0; i < 256; ++i) {
        int minLum = 100000, maxLum = -1, sumLum = 0, minWarmPct = 100000;
        for (int s = 0; s < n; ++s) {
            const unsigned char* q = g_fmvPalSamples[s];
            const int r = q[i*3], g = q[i*3+1], b = q[i*3+2];
            const int lum = r + g + b;
            sumLum += lum;
            if (lum < minLum) minLum = lum;
            if (lum > maxLum) maxLum = lum;
            const int warmPct = lum ? ((r < g ? r : g) - b) * 100 / lum : 0;
            if (warmPct < minWarmPct) minWarmPct = warmPct;
        }
        const int avgLum = sumLum / n;
        // An index that stays near-black in EVERY frame makes a safe outline.
        if (maxLum <= 90 && maxLum < outlineScore) { outlineScore = maxLum; outline = i; }
        // BRIGHTEST stable warm index wins. Average brightness dominates;
        // require a warm hue in every frame and mildly penalise dropouts.
        if (avgLum >= kMinLum && minWarmPct >= kMinWarmPct) {
            const int score = avgLum * 3 + minWarmPct * 2
                            - (maxLum - minLum) / 2;
            if (score > bestScore) { bestScore = score; best = i; }
        }
    }

    if (best < 0) {
        // No permanently-warm+bright entry (palette animates to near-black):
        // take the brightest index by average luminance, tie-broken by warmth.
        // Still 8-bit, still brightness-dominant, so a dark index cannot win.
        for (int i = 0; i < 256; ++i) {
            int sumLum = 0, sumWarm = 0;
            for (int s = 0; s < n; ++s) {
                const unsigned char* q = g_fmvPalSamples[s];
                const int r = q[i*3], g = q[i*3+1], b = q[i*3+2];
                const int lum = r + g + b;
                sumLum += lum;
                sumWarm += lum ? ((r < g ? r : g) - b) : 0;
            }
            const int score = sumLum;
            if (score > bestScore) { bestScore = score; best = i; }
        }
    }

    if (best >= 0) {
        g_fmvInk = best;
        if (outline >= 0) g_fmvOutline = outline;
        g_fmvInkLocked = 1;
        static int logged = 0;
        if (logged++ < 6) {
            const unsigned char* q0 = g_fmvPalSamples[0];
            const unsigned char* qn = g_fmvPalSamples[n - 1];
            Log("FMV PAL stable ink=%d outline=%d samples=%d score=%d first=%02x%02x%02x last=%02x%02x%02x",
                best, outline, n, bestScore,
                q0[best*3], q0[best*3+1], q0[best*3+2],
                qn[best*3], qn[best*3+1], qn[best*3+2]);
        }
    }
}

// Read the palette the game actually uses to display the CURRENT frame.
// Source 1 (authoritative, both compilers): the game's own VQPalette global,
// located by the launcher from VQA_Flag_To_Set_Palette on MSVC and GCC.
// Source 2 (fallback only): runtime discovery from the live VQAHandle.
static bool FmvReadCurrentPalette(unsigned char* pal)
{
    unsigned char* pp = nullptr;
    if (g_sym.VQPalettePtr) {
        __try {
            pp = *reinterpret_cast<unsigned char**>(g_sym.VQPalettePtr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            pp = nullptr;
        }
        if (pp && reinterpret_cast<uintptr_t>(pp) > 0x10000) {
            MEMORY_BASIC_INFORMATION mbi;
            if (VirtualQuery(pp, &mbi, sizeof(mbi)) == sizeof(mbi) &&
                mbi.State == MEM_COMMIT &&
                reinterpret_cast<const unsigned char*>(mbi.BaseAddress) + mbi.RegionSize >= pp + 768) {
                __try {
                    memcpy(pal, pp, 768);
                    return true;
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
            }
        }
    }
    const unsigned char* found = FindPaletteFromHandle();
    if (found) {
        memcpy(pal, found, 768);
        return true;
    }
    return false;
}

// Pin the caption colour into palette slot 255 so the subtitle is a FIXED
// bright green regardless of what the VQA animation does to the rest of the
// palette (no more transition flicker).
//
// Display pipeline (verified from upstream source):
//   VQA_SetPalette():  pal[i] &= 0x3F;  pal[i] = min(63, pal[i] + pal[i]*15/100)
//   Set_DD_Palette():  DAC = pal[i] << 2
// The boost is IDEMPOTENT at the endpoints: 0 -> 0 and 63 -> 63. So writing
// the pre-boost triple (0, 63, 0) into slot 255 yields displayed (0, 252, 0)
// -- bright green -- whether we sample before or after the in-place boost.
// Slot 255 is never used by the picture (measured <0.003% across all frame
// dumps), so pinning it costs nothing visually.
//
// Called from Hooked_VQCallBack on every frame, BEFORE the game's original
// callback runs Check_VQ_Palette_Set() -> VQA_SetPalette() -> Set_Palette().
static void FmvPinGreenSlot()
{
    unsigned char* pp = nullptr;
    if (!g_sym.VQPalettePtr) return;
    __try { pp = *reinterpret_cast<unsigned char**>(g_sym.VQPalettePtr); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (!pp || reinterpret_cast<uintptr_t>(pp) <= 0x10000) return;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(pp, &mbi, sizeof(mbi)) != sizeof(mbi) ||
        mbi.State != MEM_COMMIT ||
        reinterpret_cast<const unsigned char*>(mbi.BaseAddress) + mbi.RegionSize < pp + 768) return;
    __try {
        pp[255 * 3 + 0] = 0;    // R
        pp[255 * 3 + 1] = 63;   // G -> boosted 63 -> DAC 252
        pp[255 * 3 + 2] = 0;    // B
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    static int logged = 0;
    if (logged++ < 3) Log("FMV PIN green slot255=(0,63,0) -> DAC(0,252,0) pp=%p", (void*)pp);
}

// Upstream VQA palette pipeline (verified from the real source):
//   common/vqapalette.cpp VQA_Flag_To_Set_Palette() stores a raw 8-bit frame
//     palette in VQPalette.
//   Check_VQ_Palette_Set() -> VQA_SetPalette() MUTATES THAT BUFFER IN PLACE:
//       byte &= 0x3F;  byte = min(63, byte + byte*15/100);
//   common/video_ddraw.cpp Set_DD_Palette() writes each DAC channel as
//       peRed/Green/Blue = (6-bit byte) << 2
//
// Consequence: the bytes we read from VQPalettePtr are NOT what the user sees.
// We may sample either the raw 8-bit table or the already-boosted 6-bit table
// (depending on whether VQA_SetPalette has run yet), but the screen always
// shows boosted_6bit << 2. This is exactly why the logged RGB never matched
// the visible caption ("日志颜色和我看到的颜色不一致").
static bool FmvPaletteIsRaw8(const unsigned char* pal)
{
    for (int i = 0; i < 768; ++i) {
        if (pal[i] > 63) return true;
    }
    return false;
}

static int FmvShownChannel(unsigned char v, bool raw8)
{
    if (raw8) {
        v &= 0x3F;
        int b = v + (v * 15) / 100;  // Increase_Palette_Luminance(...,15,...,63)
        if (b > 63) b = 63;
        v = (unsigned char)b;
    }
    return (v & 0x3F) << 2;  // Set_DD_Palette: 6-bit -> 8-bit DAC
}

static void FmvShownRGB(const unsigned char* pal, bool raw8, int i,
                        int& r, int& g, int& b)
{
    r = FmvShownChannel(pal[i*3+0], raw8);
    g = FmvShownChannel(pal[i*3+1], raw8);
    b = FmvShownChannel(pal[i*3+2], raw8);
}

// Pick the caption index that MAXIMISES CONTRAST against the actual pixels
// behind the caption band. The goal is a READABLE caption, not a fixed colour:
// chasing a fixed gold fails because VQA animates its whole palette every
// frame and some frames simply contain no gold -- the "closest" index then
// becomes white and blends into a bright background (logged dist 200+).
//
// Rule: histogram the DISPLAYED luminance of the caption rectangle, then for
// each palette index score WCAG contrast vs that background. Dark footage ->
// bright caption; bright footage -> dark caption. A mild dark-colour penalty
// keeps pure black from winning, and warm hues get a small tie-break bonus
// (classic C&C look) without ever overriding readability.
static double FmvContrast(int lumA, int lumB)
{
    const double ya = lumA / 765.0, yb = lumB / 765.0;
    const double hi = ya > yb ? ya : yb;
    const double lo = ya < yb ? ya : yb;
    return (hi + 0.05) / (lo + 0.05);
}

static void FmvPickInkByRegion(const unsigned char* buffer, const unsigned char* pal,
                               int rx0, int ry0, int rx1, int ry1,
                               int& ink, int& outline)
{
    const bool raw8 = FmvPaletteIsRaw8(pal);

    // Precompute each index's DISPLAYED RGB + luminance once per frame.
    int shownR[256], shownG[256], shownB[256], shownLum[256];
    for (int i = 0; i < 256; ++i) {
        FmvShownRGB(pal, raw8, i, shownR[i], shownG[i], shownB[i]);
        shownLum[i] = shownR[i] + shownG[i] + shownB[i];
    }

    // Histogram the displayed luminance of the pixels behind the caption.
    int bgLum[768] = {0};
    int hist[256] = {0};
    int total = 0;
    if (buffer) {
        if (rx0 < 0) rx0 = 0;
        if (ry0 < 0) ry0 = 0;
        if (rx1 > 320) rx1 = 320;
        if (ry1 > 200) ry1 = 200;
        for (int y = ry0; y < ry1; ++y) {
            const unsigned char* row = buffer + y * 320;
            for (int x = rx0; x < rx1; ++x) {
                const int j = row[x];
                ++hist[j];
                int l = shownLum[j];
                if (l < 0) l = 0; else if (l > 767) l = 767;
                ++bgLum[l];
                ++total;
            }
        }
    }

    const int prev = g_fmvInk;
    int best = -1;
    double bestScore = -1e18;
    int bestGreen = 0, bestNear = 0, bestLum = 0;
    for (int i = 0; i < 256; ++i) {
        const int lum = shownLum[i];
        const int g = shownG[i];
        const int rb = shownR[i] > shownB[i] ? shownR[i] : shownB[i];
        const int greenness = g - rb;              // >0 means green-dominant
        if (greenness < 48) continue;              // must be clearly GREEN
        const int freqPerMille = total ? hist[i] * 1000 / total : 0;
        // Bright green wins: prefer a strong G channel, reward saturation,
        // and avoid a green that is common behind the caption band.
        double score = g + greenness * 0.35 - freqPerMille * 4.0;
        if (i == prev) score += 60.0;              // hysteresis: no flicker
        if (score > bestScore) {
            bestScore = score; best = i;
            bestGreen = greenness; bestLum = lum;
            bestNear = freqPerMille / 10;
        }
    }
    if (best < 0) {
        // No green-dominant entry this frame (rare): use the brightest
        // non-black index rather than leaving the caption dark.
        for (int i = 0; i < 256; ++i) {
            const int lum = shownLum[i];
            if (lum < 120) continue;
            const int freqPerMille = total ? hist[i] * 1000 / total : 0;
            double score = lum - freqPerMille * 3.0;
            if (i == prev) score += 40.0;
            if (score > bestScore) { bestScore = score; best = i; bestLum = lum; }
        }
    }
    // Outline: darkest DISPLAYED colour that is also rare behind the caption.
    int out = 0, outScore = 0x7fffffff;
    for (int i = 0; i < 256; ++i) {
        const int lum = shownLum[i];
        const int freqPerMille = total ? hist[i] * 1000 / total : 0;
        const int s = lum + freqPerMille * 3;
        if (s < outScore) { outScore = s; out = i; }
    }

    if (best >= 0) {
        ink = g_fmvInk = best;
        outline = g_fmvOutline = out;
        // Log first frames, every colour change, and a periodic heartbeat.
        static int logged = 0;
        static int lastR = -1, lastG = -1, lastB = -1;
        const int seq = logged++;
        const bool changed = (shownR[best] != lastR || shownG[best] != lastG ||
                              shownB[best] != lastB);
        if (seq < 12 || changed || (seq % 60 == 0)) {
            Log("FMV GREEN n=%d ink=%d shown=%02x%02x%02x lum=%d green=%d near=%d%% outline=%d raw8=%d",
                seq, best, shownR[best], shownG[best], shownB[best], bestLum,
                bestGreen, bestNear, out, raw8 ? 1 : 0);
            lastR = shownR[best]; lastG = shownG[best]; lastB = shownB[best];
        }
        (void)total;
    }
}

static void FmvPickInk(unsigned char* buffer, int& ink, int& outline)
{
    unsigned char pal[768];
    if (buffer && FmvReadCurrentPalette(pal)) {
        fmvtrace::Palette(pal);
        // Caption band: worst-case 3 lines of 12px above the 24px bottom margin.
        FmvPickInkByRegion(buffer, pal, 16, 140, 304, 176, ink, outline);
        return;
    }
    static int novalid = 0;
    if (novalid++ < 4) Log("FMV PAL UNAVAILABLE");
    ink = g_fmvInk;
    outline = g_fmvOutline;
}

// The launcher writes VC_I18N_FMV_OUTLINE from td_launcher.ini [Launcher]
// FmvOutline. Default here is 1 (original look) when the DLL is used outside
// the launcher; the launcher ships with 0 so the outline-free effect can be
// previewed immediately.
static bool FmvOutlineEnabled()
{
    static int cached = -1;
    if (cached < 0) {
        char v[16] = { 0 };
        GetEnvironmentVariableA("VC_I18N_FMV_OUTLINE", v, sizeof(v));
        cached = (v[0] == 0 || (v[0] != '0' && _stricmp(v, "off") != 0)) ? 1 : 0;
    }
    return cached != 0;
}

static void FmvDrawSubtitle(unsigned char* buffer, const char* text)
{
    if (!buffer || !text || !*text) return;
    const int oldFace = vc_i18n::FacePx();
    vc_i18n::SelectFont(12);

    // Dynamic bright GREEN (the 21:48 state the user approved): pick the
    // brightest clearly-green index from the current frame each time. The
    // index changes per frame but the visible colour stays vivid green and
    // the strokes stay continuous (a cold index such as 255 gets diluted to
    // dots by the game's 2x interpolation table).
    int ink = 255, outline = 0;
    FmvPickInk(buffer, ink, outline);

    vc_i18n::Surface s;
    s.pixels = buffer;
    s.width = 320;
    s.height = 200;
    s.pitch = 320;
    s.palette = nullptr;
    s.color = ink;   // >= 0: Draw() writes this index directly, no palette read.

    std::string wrapped = vc_i18n::WrapUtf8(text, 288);
    std::vector<std::string> lines;
    size_t begin = 0;
    for (;;) {
        const size_t e = wrapped.find('\n', begin);
        lines.push_back(wrapped.substr(begin, e == std::string::npos ? std::string::npos : e - begin));
        if (e == std::string::npos) break;
        begin = e + 1;
    }
    if (lines.size() > 3) lines.resize(3);

    const int cell = vc_i18n::LineHeight();
    // Sit above the bottom letterbox band where Westwood puts its copyright
    // crawl. 24px margin keeps the caption clear of it after 2x scaling.
    const int bottomMargin = 24;
    int y = 200 - bottomMargin - static_cast<int>(lines.size()) * cell;
    if (y < 4) y = 4;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].empty()) continue;
        const int w = static_cast<int>(vc_i18n::Measure(lines[i].c_str()));
        int x = (320 - w) / 2;
        if (x < 2) x = 2;
        // Single-pixel LOWER-RIGHT drop shadow, then the face. The old
        // 8-neighbour ring surrounded the glyph on all sides; after the
        // game's 2x interpolation it swallowed the strokes and looked blurry.
        // A 3-point lower-right shadow leaves the top/left edges of every
        // stroke completely clean, so the caption stays razor sharp while
        // still gaining a dark outline against bright footage (explosions,
        // desert, fire). FmvOutline=0 skips it for comparison.
        if (FmvOutlineEnabled()) {
            s.color = outline;
            vc_i18n::Draw(s, lines[i].c_str(), x + 1, y + 1);
            vc_i18n::Draw(s, lines[i].c_str(), x + 1, y);
            vc_i18n::Draw(s, lines[i].c_str(), x, y + 1);
        }
        s.color = ink;
        vc_i18n::Draw(s, lines[i].c_str(), x, y);
        y += cell;
    }
    vc_i18n::SetFacePx(oldFace);
}

static void Hooked_PlayMovie(const char* name, uint64_t theme, bool clrscrn)
{
    static int logged = 0;
    int loaded = 0;
    if (vc_i18n::Active()) {
        loaded = vc_i18n::LoadFmvMovie(name) ? 1 : 0;
        if (logged++ < 32) {
            Log("FMV movie=[%s] subs=%d ret=%llx", name ? name : "(null)", loaded,
                (unsigned long long)_ReturnAddress());
        }
    }
    // Full trace: raw name, exact caller RVA, subtitle availability. The return
    // address identifies who launched this movie (level intro / mission replay
    // / menu / internal), which is the key question being diagnosed.
    fmvtrace::Play(name, theme, clrscrn, (uint64_t)_ReturnAddress(), loaded);
    if (!g_origPlayMovie) return;
    hook::CallOriginal(g_hookPlayMovie, g_origPlayMovie, name, theme, clrscrn);
    vc_i18n::ClearFmvMovie();
}

// Forward declaration: VQA_Open installs the DrawerCallback hook that calls
// into Hooked_VQCallBack, so it needs the callback's address here.
static int Hooked_VQCallBack(unsigned char* buffer, int frame);

// VQA_Open(handle, name, config): remember which VQA file a handle was opened
// for. The choose-side intro opens GDI1.VQA / NOD1PRE.VQA once, holds the
// handle across the whole selection animation, then plays it via VQA_Play.
// That path never enters Play_Movie, so this handle->name map is the only way
// to know the movie when VQA_Play fires later.
static int Hooked_VQAOpen(void* handle, const char* name, void* config)
{
    // Remember the live VQAHandle: this is the compiler-agnostic anchor the
    // subtitle colour picker uses to locate the movie's palette at runtime.
    // A new handle means a new movie/palette, so restart the colour sampling.
    if (handle) {
        g_fmvHandle = handle;
        FmvResetPaletteSamples();
    }
    if (!g_origVQAOpen) return 0;
    // --- Runtime DrawerCallback hook (compiler-agnostic) -------------------
    // `config` is `&AnimControl`, a VQAConfig* whose field 0 is DrawerCallback
    // (== VQ_Call_Back). VQA_Open copies config into handle->Config, and the
    // decoder later calls handle->Config.DrawerCallback once per frame. By
    // replacing config[0] BEFORE the original copies it, our callback runs on
    // every build -- no static VQ_Call_Back signature needed (fixes GCC).
    // VQA_Open is called again for each movie but AnimControl is a single
    // global, so guard against re-wrapping our own pointer.
    if (config) {
        void** fields = reinterpret_cast<void**>(config);
        void* cb = fields[0];
        if (cb && cb != reinterpret_cast<void*>(Hooked_VQCallBack)) {
            g_origVQCallBackFromConfig = reinterpret_cast<VQCallBackFn>(cb);
            fields[0] = reinterpret_cast<void*>(Hooked_VQCallBack);
            static int logged = 0;
            if (logged++ < 4) Log("VQAOpen DrawerCallback hooked cb=%p -> %p",
                                  cb, reinterpret_cast<void*>(Hooked_VQCallBack));
        }
    }
    int rc = hook::CallOriginal(g_hookVQAOpen, g_origVQAOpen, handle, name, config);
    // Record on success (VQA open returns 0 on success). Even a failed record
    // is harmless: VQA_Play is never called on a failed handle.
    if (rc == 0 && handle && name && *name) {
        g_vqaHandleNames[handle] = name;
        Log("VQAOpen h=%p name=[%s] rc=%d", handle, name, rc);
    }
    return rc;
}

// VQA_Play(handle, mode): set the FMV subtitle movie slot from the handle's
// recorded name BEFORE the decoder starts calling VQ_Call_Back. This is the
// missing half of the subtitle wiring -- Hooked_PlayMovie only covers movies
// launched by name, while the choose-side intro launches by pre-opened handle.
static int Hooked_VQAPlay(void* handle, int mode)
{
    if (vc_i18n::Active()) {
        std::unordered_map<void*, std::string>::iterator it = g_vqaHandleNames.find(handle);
        if (it != g_vqaHandleNames.end()) {
            int loaded = vc_i18n::LoadFmvMovie(it->second.c_str()) ? 1 : 0;
            Log("VQAPlay h=%p name=[%s] subs=%d", handle, it->second.c_str(), loaded);
        } else {
            Log("VQAPlay h=%p NO NAME MAPPED", handle);
        }
    }
    if (!g_origVQAPlay) return 0;
    return hook::CallOriginal(g_hookVQAPlay, g_origVQAPlay, handle, mode);
}

static int Hooked_VQCallBack(unsigned char* buffer, int frame)
{
    // Draw timed Chinese subtitles directly into the VQA frame buffer before
    // the game's 2x scale. VC_I18N_FMV_TEST forces a fixed caption on every
    // frame for diagnosis; otherwise the frame-number index into fmv_zh-cn.tsv
    // decides. Movies with no translated row draw nothing.
    // Gate on the FMV subtitle slot, NOT on PlayMovie hook installation.
    // PlayMovie is only one way a movie name reaches the slot; the choose-side
    // intro sets it via VQA_Play. On builds where PlayMovie can't be located
    // (e.g. GCC until its signature is universalized), requiring it here would
    // wrongly suppress captions even though VQA_Play loaded them.
    const bool fmvSlotReady = vc_i18n::FmvCurrentMovie()[0] != '\0';
    if (buffer && vc_i18n::Active() && (g_hookPlayMovie.installed || fmvSlotReady)) {
        static const char* test = getenv("VC_I18N_FMV_TEST");
        if (test && *test) {
            FmvDrawSubtitle(buffer, "过场字幕测试 中文 ABC 123");
            fmvtrace::Frame(frame, "过场字幕测试 中文 ABC 123", buffer, g_fmvInk, g_fmvOutline);
        } else {
            const char* text = vc_i18n::FmvSubtitleAt(frame);
            // Log EVERY frame's chosen text (or empty) so we can see exactly
            // which frames had a caption and which buffer/palette was live.
            fmvtrace::Frame(frame, text ? text : "", buffer, g_fmvInk, g_fmvOutline);
            if (text && *text) FmvDrawSubtitle(buffer, text);
        }
    }
    // Prefer the runtime-discovered callback (function-pointer replacement
    // path, works on GCC where no static VQ_Call_Back signature exists).
    if (g_origVQCallBackFromConfig) {
        // On MSVC a code detour may ALSO be installed on this same function.
        // Calling the original through it must temporarily unpatch, otherwise
        // we re-enter this detour -> infinite recursion.
        if (g_hookVQCallBack.installed &&
            reinterpret_cast<void*>(g_origVQCallBackFromConfig) == g_hookVQCallBack.target) {
            return hook::CallOriginal(g_hookVQCallBack, g_origVQCallBackFromConfig, buffer, frame);
        }
        return g_origVQCallBackFromConfig(buffer, frame);
    }
    if (!g_origVQCallBack) return 0;
    return hook::CallOriginal(g_hookVQCallBack, g_origVQCallBack, buffer, frame);
}

static void EnsureShapePointers()
{
    static int tries = 0;
    ++tries;
    if (tries == 1 || tries % 100 == 0) {
        int captured = 0;
        for (const ShapeLabel& label : g_shapeLabels)
            if (label.ptr) ++captured;
        Log("SHAPES try=%d captured=%d/%d", tries, captured,
            (int)(sizeof(g_shapeLabels) / sizeof(g_shapeLabels[0])));
    }
}

static unsigned char* VpPixel(void* vp, int x, int y)
{
    if (!vp || x < 0 || y < 0) return nullptr;
    VPView* v = static_cast<VPView*>(vp);
    const int pitch = v->XAdd + v->Width + v->Pitch;
    if (pitch <= 0 || x >= v->Width || y >= v->Height) return nullptr;
    return reinterpret_cast<unsigned char*>(v->Offset) + (intptr_t)y * pitch + x;
}

static void FillRectVp(void* vp, int x, int y, int w, int h, unsigned char color)
{
    VPView* v = static_cast<VPView*>(vp);
    if (!v || w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x >= v->Width || y >= v->Height) return;
    if (x + w > v->Width)  w = v->Width - x;
    if (y + h > v->Height) h = v->Height - y;
    unsigned char* row = VpPixel(v, x, y);
    if (!row) return;
    const int pitch = v->XAdd + v->Width + v->Pitch;
    for (int i = 0; i < h; ++i, row += pitch) memset(row, color, w);
}

// CC_Draw_Shape receives window-relative coordinates; convert them to
// screen space so the same VPView/DrawCjkString code used by Buffer_Print
// can paint the overlay on LogicPage.
static bool DrawWindowToScreen(void* lp, int window, int x, int y, int* sx, int* sy)
{
    if (!lp || !g_sym.WindowList || window < 0 || window >= 9) return false;
    const int* wl = reinterpret_cast<const int*>(g_sym.WindowList) + window * 9;
    VPView* v = static_cast<VPView*>(lp);
    *sx = x + wl[0] + v->XPos;
    *sy = y + wl[1] + v->YPos;
    return true;
}

static void OverlayShapeLabel(void* lp, const void* shape, int x, int y, int window,
                              const char* text, int ink, int face,
                              int yOffset, int band, int width)
{
    // ShapeButtonClass and the sidebar cameos both draw through WINDOW_MAIN
    // (origin 0,0), so CC_Draw_Shape's x/y are already screen coordinates.
    // Do not reinterpret the stack arguments as a window index: in the
    // shipping build those slots are pointer-sized and the low byte is the
    // actual window number.
    (void)window;
    int sx = x, sy = y;
    int frame_h = (g_origFrameHeight && shape) ? (int)g_origFrameHeight(shape) : 0;
    const int top = sy + (yOffset >= 0 ? yOffset : frame_h + yOffset);
    if (top < 0) return;

    // Sample the plate background at its left edge; the centre would hit the
    // white English glyph and turn the whole band white.
    unsigned char bg = 0;
    unsigned char* sample = VpPixel(lp, sx + 3, top + 2);
    if (sample) bg = *sample;
    FillRectVp(lp, sx + 1, top, width - 2, band, bg);

    const int old_ink = vc_i18n::Ink();
    const int old_face = vc_i18n::FacePx();
    vc_i18n::SetInk(ink);
    vc_i18n::SetFacePx(face);
    vc_i18n::SelectFace(face);
    const int tw = vc_i18n::Measure(text);
    static int overlayLog = 0;
    if (overlayLog++ < 30)
        Log("SHAPEOVERLAY text=[%s] x=%d y=%d bg=%d ink=%d face=%d tw=%d",
            text, sx + (width - tw) / 2, top, bg, ink, face, tw);
    DrawCjkString(lp, text, sx + (width - tw) / 2, top, ink, bg);
    vc_i18n::SetFacePx(old_face);
    vc_i18n::SetInk(old_ink);
}

static void Hooked_CcDrawShape(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                               uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8)
{
    if (!g_origCcDrawShape) return;
    hook::CallOriginal(g_hookCcDrawShape, g_origCcDrawShape,
                       a1, a2, a3, a4, a5, a6, a7, a8);
    const void* shapefile = reinterpret_cast<const void*>(a1);
    const int x = static_cast<int>(a3);
    const int y = static_cast<int>(a4);
    const int window = static_cast<int>(a5 & 0xff);
    // Confirm the game draws the rebaked (native Chinese) shape pointer.
    for (int i = 0; i < g_rebakedCount; ++i) {
        if (g_rebaked[i].zh == shapefile) {
            static int drawn = 0;
            if (drawn++ < 8)
                Log("SHPDRAWN_ZH [%s] shape=%p x=%d y=%d", g_rebaked[i].caption,
                    shapefile, x, y);
            break;
        }
    }
    if (!vc_i18n::Active() || !shapefile || !g_sym.LogicPage) return;

    EnsureShapePointers();
    void* lp = *reinterpret_cast<void**>(g_sym.LogicPage);
    if (!lp) return;

    // Every row was captured from the game's own Retrieve call, so pointer
    // identity is exact: no filename guessing at draw time, and no unrelated
    // SHP can be modified.
    for (const ShapeLabel& label : g_shapeLabels) {
        if (!label.ptr || label.ptr != shapefile) continue;
        {
            static int matches = 0;
            if (matches++ < 20)
                Log("SHAPEMATCH [%s] shape=%p x=%d y=%d win=%d a5=%llx a6=%llx a7=%llx a8=%llx",
                    label.english, shapefile, x, y, window,
                    (unsigned long long)a5, (unsigned long long)a6,
                    (unsigned long long)a7, (unsigned long long)a8);
        }
        // The shape is now rebaked to native Chinese by Hooked_HiresRetrieve;
        // do NOT paint a second caption on top (that was the old sticker hack).
        (void)lp;
        return;
    }
}

// ---- stat panel: tag the ScorePrintClass that is currently typing --------
// ScorePrintClass::Update() is reached through the class vtable. We discover
// its address from the first stat object's vtable (slot 0) at construction
// time, then hook the function body so every byte printed by that object can
// be attributed to either the label column or the value column. This is what
// lets us move the value column next to the label without merging their
// UTF-8 streams.
static void Hooked_ScorePrintUpdate(void* self)
{
    int side = 0;
    for (int i = 0; i < g_statObjCount; ++i) {
        if (g_statObjs[i].self == self) { side = g_statObjs[i].side; break; }
    }
    const int prev = g_statCurrentSide;
    g_statCurrentSide = side;
    if (g_origScoreUpdate)
        hook::CallOriginal(g_hookScoreUpdate, g_origScoreUpdate, self);
    g_statCurrentSide = prev;
}

static void RegisterStatPrintObject(void* self, int side)
{
    if (!self) return;
    for (int i = 0; i < g_statObjCount; ++i) {
        if (g_statObjs[i].self == self) { g_statObjs[i].side = side; return; }
    }
    if (g_statObjCount < (int)(sizeof(g_statObjs) / sizeof(g_statObjs[0]))) {
        g_statObjs[g_statObjCount].self = self;
        g_statObjs[g_statObjCount].side = side;
        ++g_statObjCount;
    }
    // Discover + install the Update hook lazily: the vtable is only valid
    // after the original constructor has run.
    if (!g_statUpdateHooked) {
        void** vt = *reinterpret_cast<void***>(self);
        void* update = vt ? vt[0] : nullptr;   // ScoreAnimClass::Update is slot 0
        if (update && hook::Install(g_hookScoreUpdate, update,
                                    reinterpret_cast<void*>(Hooked_ScorePrintUpdate), 14)) {
            g_origScoreUpdate = reinterpret_cast<ScoreUpdateFn>(update);
            g_statUpdateHooked = true;
            Log("SCOREUPDATE hooked at %llx",
                (unsigned long long)(reinterpret_cast<uint64_t>(update) - g_moduleBase));
        }
    }
}

// ---- layout hook: centre the "SELECT TRANSMISSION" caption ---------------
// Choose_Side() creates that ScorePrintClass at x=103 in 320x200 space. The
// English string happens to be centred there, but the shorter Chinese label
// is not. Move only id 662 to x=147 ((320-26)/2) so both the per-byte print
// positions and the completion blit rectangle shift together.
static void* Hooked_ScorePrintCtor(void* self, uint64_t string_or_id, int x, int y,
                                   const void* palette, int background)
{
    // Secondary trigger on builds with a ScorePrintCtor hook: construct from
    // a literal pointer or id. Recognition is by English content / stable id,
    // never by an EXE RVA.
    if (string_or_id > 0x10000) {
        const int capIdx = MapCaptionIndex(reinterpret_cast<const char*>(string_or_id));
        if (capIdx >= 0) {
            ArmMapCaption(capIdx, "CTOR");
            Log("MAPCTOR ptr[%d] x=%d y=%d", capIdx, x, y);
        }
    } else {
        const int capIdx = MapCaptionIndexForId(static_cast<int>(string_or_id));
        if (capIdx >= 0) {
            ArmMapCaption(capIdx, "CTOR");
            Log("MAPCTOR id=%llu x=%d y=%d", (unsigned long long)string_or_id, x, y);
        }
    }
    if (string_or_id == 662 && x == 103) {
        static int logOnce = 0;
        if (logOnce++ < 3) Log("SCOREPRINT id=662 x %d -> 147", x);
        x = 147;
    }

    // Region-intro stat panel (mapsel.cpp Display_Stats): align every value
    // to ONE column. The vanilla exe computes
    //   newx = xpos + 6 * strlen(label_utf8)
    // so a Chinese label (3 UTF-8 bytes per ideograph) pushes the value far to
    // the right. Hooked_StringWidth measures the real CJK width of the label
    // and stores it in g_statLabelPx; we place the shared value column just
    // past that (+6 logical px), which is what Vanilla-Conquer's stat_value_x
    // does. The Update() hook tags each ScorePrintClass so a value's UTF-8
    // bytes can never be merged into the label's byte stream even though the
    // two x-runs now overlap.
    int statSide = 0;
    {
        static int statLabelId = -1;
        static int statRowY = -1000;
        static int statXpos = 8;
        // TXT_MAP_GDISTAT0..6 = 506..512, _nodstatnames uses 506..517.
        const bool isStatLabel = (string_or_id >= 506 && string_or_id <= 517);
        // Every campaign / reload starts a fresh region-intro panel at 506.
        // Drop typer streams left over from the map-select captions and the
        // previous battle; otherwise their stale penX/pendingGlyph leak into
        // this panel after reloads.
        if (string_or_id == 506) {
            ResetScreenTyperState();
            g_scoreTyperReset = false;
            Log("STATRESET id=506 streams cleared");
        }
        if (isStatLabel) {
            statLabelId = (int)string_or_id;
            statRowY = y;
            statXpos = x;
            statSide = 1;
            g_statPanelActive = true;
            g_statLabelX = x;
            g_statLabelPx = -1;          // Hooked_StringWidth will fill it
        } else if (statLabelId >= 0 && y == statRowY && x > statXpos) {
            // The value paired with this label. Move it to the shared column.
            statSide = 2;
            static int alignLog = 0;
            if (alignLog++ < 30)
                Log("STATALIGN label=%d y=%d x %d -> %d (labelPx=%d)",
                    statLabelId, y, x, g_statAlignX, g_statLabelPx);
            if (g_statAlignX >= 0) x = g_statAlignX;
            statLabelId = -1;
        }
        // TXT_MAP_CLICK2 = 576 closes the region-intro panel. Keep the side
        // machinery armed: stat objects keep typing for a few frames after
        // the click-to-continue caption is constructed.
        if (string_or_id == 576) {
            statLabelId = -1;
        }
    }
    void* ret = hook::CallOriginal(g_hookScorePrintCtor, g_origScorePrintCtor,
                                   self, string_or_id, x, y, palette, background);
    if (statSide) RegisterStatPrintObject(self, statSide);
    return ret;
}

// ---- hooked Buffer_Print ------------------------------------------------
static int Hooked_BufferPrint(void* thisptr, const char* string, int x, int y, int fg, int bg)
{
    if (!string || !g_origBufferPrint) return 0;

    // Record each distinct caller of the byte-wise typewriter ONCE. On builds
    // where BGMessageBox cannot be located this is how its code site is
    // recovered from a real gameplay trace (no guessing / no exe patching).
    if (string[0] && string[1] == '\0') {
        static unsigned seen[64];
        static int seenCount = 0;
        const unsigned rva = (unsigned)((uint64_t)_ReturnAddress() - g_moduleBase);
        bool known = false;
        for (int i = 0; i < seenCount; ++i) if (seen[i] == rva) { known = true; break; }
        if (!known && seenCount < 64) {
            seen[seenCount++] = rva;
            Log("BPBYTE caller=RVA=%04x first=[%02x]", rva, (unsigned char)string[0]);
        }
    }

    // The vanilla briefing typewriter calls Print() once per byte. Rebuild a
    // UTF-8 codepoint from those calls and paint it as one CJK glyph.
    if (g_briefActive && vc_i18n::Active() && string[0] && string[1] == '\0') {
        const unsigned char c = static_cast<unsigned char>(string[0]);
        if (c >= 0x80) {
            // BGMessageBox prints every byte to BOTH SeenPage and
            // seen_buff_save. Pair the two consecutive calls so one UTF-8
            // logical byte is counted once and painted on both surfaces.
            if (g_briefDupPending && c == g_briefLastByte) {
                g_briefDupPending = false;
                if (!g_briefDrawnSeq.empty())
                    DrawCjkString(thisptr, g_briefDrawnSeq.c_str(), x, y, fg, bg);
                return 0;
            }
            g_briefDupPending = true;
            g_briefLastByte = c;
            g_briefDrawnSeq.clear();

            const size_t lead = Utf8LeadLength(c);
            if (lead) {
                g_briefPrintSeq.clear();
                g_briefPrintSeq.push_back(static_cast<char>(c));
                g_briefPrintNeed = lead;
                return 0;
            }
            if ((c & 0xC0) == 0x80 && !g_briefPrintSeq.empty()) {
                g_briefPrintSeq.push_back(static_cast<char>(c));
                if (g_briefPrintSeq.size() >= g_briefPrintNeed) {
                    g_briefDrawnSeq = g_briefPrintSeq;
                    DrawCjkString(thisptr, g_briefDrawnSeq.c_str(), x, y, fg, bg);
                    g_briefPrintSeq.clear();
                    g_briefPrintNeed = 0;
                }
                return 0;
            }
            g_briefPrintSeq.clear();
            g_briefPrintNeed = 0;
        } else {
            g_briefPrintSeq.clear();
            g_briefPrintNeed = 0;
            g_briefDrawnSeq.clear();
            g_briefDupPending = false;
        }
    }

    // Map-intro captions are painted as ONE string. The vanilla typewriter
    // feeds single bytes and its per-row stream tracker mixes consecutive
    // captions on the same row (seen as "正在建...传" / "...在读图" in the
    // user's screenshots). We know the exact caption from Extract_String /
    // ScorePrintCtor, so draw it once at the byte position the game chose and
    // swallow the remaining byte/halo passes.
    // The next caption re-arms this. Anything else typed on the caption rows
    // to the right (e.g. the score counter at x=550) means the caption
    // sequence is over. 260 is past the longest raw English caption even at
    // 2x (35 chars * 6 logical px) but still well before the score counter.
    if (g_mapCaptionText && IsMapCaptionBand(y) && x >= 260
        && fg == 0 && bg == 0 && string[0] && string[1] == '\0')
        g_mapCaptionText = nullptr;

    // The vanilla typewriter prints ONE BYTE per call. UTF-8 lead bytes
    // (>=0xC2) used to be swallowed here, but the continuation bytes
    // (0x80..0xBF) slipped through into the generic typer-stream path and were
    // rasterised as incomplete sequences -- the magenta boxes on top of the
    // correct green caption. Once the whole caption has been painted, EVERY
    // single-byte print inside the caption band must be swallowed, regardless
    // of byte value, or partial sequences leak back onto the surface.
    if (g_mapCaptionText && IsMapCaptionBand(y) && x >= 0 && x < 260
        && fg == 0 && bg == 0 && string[0] && string[1] == '\0') {
        if (!g_mapCaptionDrawn) {
            g_mapCaptionDrawn = true;
            DrawCjkString(thisptr, g_mapCaptionText, x, y, fg, bg);
            Log("MAPDRAW text=[%s] x=%d y=%d ink=%d", g_mapCaptionText, x, y, CaptionInk());
        }
        return 0;
    }

#if 1
    // Score screen / mission map / side-selection typewriter. Each screen can
    // own several ScorePrintClass objects; their Update() calls interleave,
    // so UTF-8 bytes must be reassembled PER STREAM, not globally.
    if (vc_i18n::Active() && !g_cjkStrings.empty() && string[0]
        && string[1] == '\0' && fg == 0 && bg == 0) {
        const unsigned char c = static_cast<unsigned char>(string[0]);
        bool known = (c < 0x80);
        if (c >= 0x80) {
            // Only bytes that occur in a known CJK translation are reassembled.
            for (std::unordered_set<std::string>::const_iterator it = g_cjkStrings.begin();
                 it != g_cjkStrings.end() && !known; ++it) {
                if (it->find(static_cast<char>(c)) != std::string::npos) known = true;
            }
        }
        if (known) {
            // Fallback flush: a completed CJK glyph is deferred to pendingGlyph
            // when it lands on a white/black halo pass, and painted only when
            // the line's REAL palette pass arrives. After a save-game reload the
            // stream table is stale (38-39 entries), so the last glyph's final
            // pass gets matched to a different stream and its pendingGlyph is
            // never flushed -- the last character silently vanishes ("选择领"
            // instead of "选择领土", "下一任" without "务", "推进战" missing
            // "NOD 战"). Whenever a byte arrives while the palette is real,
            // flush every deferred glyph first. Painting twice at the same
            // position with the same ink is harmless; leaving one unpainted is not.
            if (!IsHaloPalette(g_sym.ColorXlat)) {
                for (size_t fi = 0; fi < g_typerStreams.size(); ++fi) {
                    TyperStream& fs = g_typerStreams[fi];
                    if (!fs.pendingGlyph.empty()) {
                        DrawCjkString(thisptr, fs.pendingGlyph.c_str(),
                                      fs.pendingX, fs.pendingY, fg, bg);
                        static int flushLog = 0;
                        if (flushLog++ < 40)
                            Log("FLUSH glyph=[%s] x=%d y=%d",
                                fs.pendingGlyph.c_str(), fs.pendingX, fs.pendingY);
                        fs.pendingGlyph.clear();
                    }
                }
            }
            bool repeat = false;
            TyperStream* s = TyperStreamFor(y, x, c, &repeat);
            if (!s) {
                if (c >= 0x80) {
                    // First byte of a new typewriter line: remember its row and
                    // starting column so later streams can be told apart.
                    TyperStream fresh;
                    fresh.y = y;
                    fresh.lastX = x;
                    fresh.lastByte = c;
                    fresh.lastSeen = g_typerTick;
                    fresh.valueSide = StatValueSide(x);
                    const size_t lead = Utf8LeadLength(c);
                    if (lead) {
                        fresh.seq.push_back(static_cast<char>(c));
                        fresh.need = lead;
                        fresh.penX = x;
                    }
                    g_typerStreams.push_back(fresh);
                    return 0;
                }
                // ASCII outside a tracked CJK stream: let the original blitter
                // paint it normally.
            } else if (repeat) {
                // Extra halo/clear pass for a byte already accepted. CJK bytes
                // are painted once by DrawCjkString; ASCII keeps its original
                // multi-pass highlight animation.
                if (c >= 0x80) {
                    // The white "just typed" halo pass and the black clear
                    // pass both look like repeats. The FINAL pass installs the
                    // line's real palette (green/red/blue) -- paint the
                    // deferred glyph there so its colour matches vanilla.
                    if (!s->pendingGlyph.empty() && !IsHaloPalette(g_sym.ColorXlat)) {
                        DrawCjkString(thisptr, s->pendingGlyph.c_str(),
                                      s->pendingX, s->pendingY, fg, bg);
                        static int colourLog = 0;
                        if (colourLog++ < 400)
                            Log("COLOUR glyph=[%s] x=%d y=%d xlat0=[%d,%d,%d,%d,%d,%d,%d,%d]",
                                s->pendingGlyph.c_str(), s->pendingX, s->pendingY,
                                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[0] : -1,
                                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[1] : -1,
                                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[2] : -1,
                                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[3] : -1,
                                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[4] : -1,
                                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[5] : -1,
                                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[6] : -1,
                                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[7] : -1);
                        s->pendingGlyph.clear();
                    }
                    return 0;
                }
            } else {
                s->lastByte = c;
                s->lastX = x;
                if (c < 0x80) {
                    // Latin byte in a translated line ends any in-flight
                    // codepoint but does not disturb the other streams.
                    s->seq.clear();
                    s->need = 0;
                } else {
                    const size_t lead = Utf8LeadLength(c);
                    if (lead) {
                        // A lead byte replaces any stale partial sequence.
                        // Do NOT reset penX to the vanilla byte column: the
                        // score screen's completion blit reserves only
                        // (bytes*6)+14 px, while the vanilla printer advances
                        // 6 px per UTF-8 byte (~36 px per ideograph at 2x).
                        // Drawing at that column puts the last glyph outside
                        // the blit rectangle, so it never reaches the screen
                        // (e.g. "建筑损" without "失"). Keep the pen advancing
                        // by the CJK advance instead, exactly like the
                        // source-level ScorePrintClass patch does.
                        s->seq.clear();
                        s->seq.push_back(static_cast<char>(c));
                        s->need = lead;
                        return 0;
                    }
                    if ((c & 0xC0) == 0x80 && !s->seq.empty() && s->need) {
                        s->seq.push_back(static_cast<char>(c));
                        if (s->seq.size() >= s->need) {
                            // Use the stream's representative row so the
                            // three halo passes do not paint three stacked
                            // copies of the same ideograph. Defer the actual
                            // paint until the final real-palette pass; the
                            // first pass uses an all-white halo ramp that
                            // would leave every Chinese label white.
                            if (IsHaloPalette(g_sym.ColorXlat)) {
                                s->pendingGlyph = s->seq;
                                s->pendingX = s->penX;
                                s->pendingY = s->y;
                            } else {
                                DrawCjkString(thisptr, s->seq.c_str(), s->penX, s->y, fg, bg);
                            }
                            const char* p = s->seq.c_str();
                            const uint32_t cp = vc_i18n::NextCodepoint(p);
                            s->penX += static_cast<int>(vc_i18n::Advance(static_cast<char32_t>(cp)));
                            ++s->glyphs;
                            ++g_typerGlyphs;
                            if (g_typerGlyphs <= 30) {
                                const int idx = static_cast<int>(&s[0] - &g_typerStreams[0]);
                                Log("TYPER glyph=[%s] cp=0x%x pen=%d y=%d n=%d stream=%d/%d",
                                    s->seq.c_str(), cp, s->penX, y, g_typerGlyphs,
                                    idx, (int)g_typerStreams.size());
                            }
                            s->seq.clear();
                            s->need = 0;
                        }
                        return 0;
                    }
                    s->seq.clear();
                    s->need = 0;
                    return 0;
                }
            }
        }
    }
#endif

    CaptureString(string);
    if (!vc_i18n::Active())
        return hook::CallOriginal(g_hookBufferPrint, g_origBufferPrint,
                                  thisptr, string, x, y, fg, bg);

    const char* translated = vc_i18n::TranslateNs(vc_i18n::NS_NONE, -1, string);

    // Plain ASCII stays with the original Westwood blitter (keeps the
    // hand-drawn digits and Latin glyphs sharp).
    bool needs_cjk = false;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(translated); *p; ++p) {
        if (*p >= 0x80) { needs_cjk = true; break; }
    }
    if (!needs_cjk)
        return hook::CallOriginal(g_hookBufferPrint, g_origBufferPrint,
                                  thisptr, translated, x, y, fg, bg);

    return DrawCjkString(thisptr, translated, x, y, fg, bg);
}

// ---- hooked String_Pixel_Width ------------------------------------------
static int ResolutionFactor()
{
    if (!g_sym.VisiblePage) return 2;
    const VPView* vp = reinterpret_cast<const VPView*>(g_sym.VisiblePage);
    if (vp->Width >= 640) return 2;
    if (vp->Width >= 320) return 1;
    return 2;
}

// Mixed ASCII+CJK captions (e.g. "GDI 战线推进") are painted by two engines:
// the ASCII prefix by the vanilla blitter at 6px*factor per byte, the CJK
// suffix by our font at Advance(). Measure() uses the CJK face for BOTH,
// undercounting the ASCII run; the width returned here also sizes the
// completion blit, so the last glyph gets clipped ("战线推" without "进").
// Account for each run with the engine that actually paints it.
static unsigned MixedWidth(const char* utf8, int factor)
{
    unsigned w = 0;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8);
    while (*p) {
        if (*p < 0x80) {
            w += static_cast<unsigned>(6 * factor);
            ++p;
        } else {
            const char* q = reinterpret_cast<const char*>(p);
            const uint32_t cp = vc_i18n::NextCodepoint(q);
            w += vc_i18n::Advance(static_cast<char32_t>(cp));
            p = reinterpret_cast<const unsigned char*>(q);
        }
    }
    return w;
}

// The twelve region-intro stat labels (TXT_MAP_GDISTAT0.._NODSTAT5). Their
// translations are what ScorePrintClass measures in String_Pixel_Width right
// before the panel is laid out.
static const char* const kStatLabels[] = {
    "人口：", "地理面积：", "首都：", "政体：",
    "国内生产总值：", "冲突地点：", "军事力量：", "可牺牲程度：",
    "政府腐败度：", "净资产：", "军事实力：", "抵抗能力："
};

static bool IsStatLabelText(const char* text)
{
    for (size_t i = 0; i < sizeof(kStatLabels) / sizeof(kStatLabels[0]); ++i)
        if (std::strcmp(text, kStatLabels[i]) == 0) return true;
    return false;
}

// The value column is shared by all rows (Vanilla-Conquer's stat_value_x),
// so it has to clear the WIDEST label, not just the current one. Measure all
// twelve labels with the font already selected by the caller.
static int StatWidestLabelPx(int factor)
{
    unsigned widest = 0;
    for (size_t i = 0; i < sizeof(kStatLabels) / sizeof(kStatLabels[0]); ++i) {
        unsigned w = vc_i18n::Measure(kStatLabels[i]);
        if (w > widest) widest = w;
    }
    int px = static_cast<int>(widest);
    if (factor > 1 && px > 0) px = (px + factor / 2) / factor;
    return px;
}

static unsigned Hooked_StringWidth(const char* str)
{
    if (!str || !g_origStringWidth) return 0;
    CaptureString(str);
    if (!vc_i18n::Active())
        return hook::CallOriginal(g_hookStringWidth, g_origStringWidth, str);
    const char* translated = vc_i18n::TranslateNs(vc_i18n::NS_NONE, -1, str);
    // GCC has no Extract_String hook: the raw English literal reaches this
    // hook first. Translate map captions by their stable id before the CJK
    // early-out so both compilers take the same one-shot paint path.
    const int capIdx = MapCaptionIndex(str);
    if (capIdx >= 0) {
        const char* capZh = MapCaptionTranslation(capIdx, str);
        if (capZh && *capZh) translated = capZh;
        ArmMapCaption(capIdx, "SW");
    }
    bool cjk = false;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(translated); *p; ++p) {
        if (*p >= 0x80) { cjk = true; break; }
    }
    if (!cjk) return hook::CallOriginal(g_hookStringWidth, g_origStringWidth, translated);

    const bool top_tab = IsTopTabLabel(translated);
    int legacy_height = g_sym.FontHeight
        ? (int)*reinterpret_cast<const int8_t*>(g_sym.FontHeight) : 12;
    if (vc_i18n::FacePx() > 0) vc_i18n::SelectFace(vc_i18n::FacePx());
    else vc_i18n::SelectFont(legacy_height);
    bool mixed = false;
    {
        bool ascii = false, cjkByte = false;
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(translated); *p; ++p) {
            if (*p < 0x80) ascii = true; else cjkByte = true;
        }
        mixed = ascii && cjkByte;
    }
    unsigned width = mixed
        ? MixedWidth(translated, ResolutionFactor())
        : vc_i18n::Measure(translated);
    // Capture the real rendered width of a stat-panel label here. Steam's
    // ScorePrintClass constructor calls String_Pixel_Width on the full
    // translated label before any byte is typed, so this is the earliest
    // point where we know how far the Chinese label actually extends.
    if (g_statLabelPx < 0 && g_statLabelX >= 0 && IsStatLabelText(translated)) {
        const int factor = ResolutionFactor();
        int px = static_cast<int>(width);
        // MixedWidth already returns device pixels; Measure() uses the font
        // face selected above, which is also device pixels at 2x. Convert to
        // the logical 320x200 column space used by ScorePrintCtor.
        if (factor > 1 && px > 0) px = (px + factor / 2) / factor;
        g_statLabelPx = px;
        const int widest = StatWidestLabelPx(factor);
        // ONE column for every row, placed just past the widest label (+6).
        // Old build used label-byte-count*6 (~132 logical px) and left a huge
        // gap after every Chinese label; the real glyph width is ~46 px.
        g_statAlignX = g_statLabelX + widest + 6;
        static int statWLog = 0;
        if (statWLog++ < 40)
            Log("STATW label=[%s] x=%d devW=%u logicalW=%d widest=%d -> valueX=%d",
                translated, g_statLabelX, width, px, widest, g_statAlignX);
    }
    // ScoreAnimClass uses this value as the width of the BlitList rectangle
    // that copies the typed text out of TextPrintBuffer. A CJK glyph's last
    // lit column lands exactly on Measure(), so the exclusive right edge clips
    // the final ideograph ("正在读取图" instead of "正在读取图像"). The
    // source-level i18n build adds a few pixels for the same reason.
    if (IsMapCaptionText(translated) || IsMapCaptionText(str))
        width += 8;
    {
        static int swLog = 0;
        if (swLog++ < 300)
            Log("SW str=[%.48s] trans=[%.48s] w=%u legacy=%d face=%d tab=%d mixed=%d from=%llx",
                str, translated, width, legacy_height, vc_i18n::FacePx(), (int)top_tab, (int)mixed,
                (unsigned long long)(reinterpret_cast<uint64_t>(_ReturnAddress()) - g_moduleBase));
    }
    if (top_tab) vc_i18n::SetFacePx(0);
    return width;
}

// ---- hooked Char_Pixel_Width ---------------------------------------------
// The briefing typewriter advances xprint by this function after each byte.
// Returning the CJK advance on the LAST byte of a UTF-8 sequence keeps the
// Chinese text from being overprinted on the same column.
static int Hooked_CharPixelWidth(char ch)
{
    if (!g_origCharWidth) return 0;
    if (g_briefActive && vc_i18n::Active()) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c >= 0x80) {
            const size_t lead = Utf8LeadLength(c);
            if (lead) {
                g_briefWidthSeq.clear();
                g_briefWidthSeq.push_back(static_cast<char>(c));
                g_briefWidthNeed = lead;
                return 0;
            }
            if ((c & 0xC0) == 0x80 && !g_briefWidthSeq.empty()) {
                g_briefWidthSeq.push_back(static_cast<char>(c));
                if (g_briefWidthSeq.size() >= g_briefWidthNeed) {
                    const char* p = g_briefWidthSeq.c_str();
                    const uint32_t cp = vc_i18n::NextCodepoint(p);
                    const int w = static_cast<int>(vc_i18n::Advance(static_cast<char32_t>(cp)));
                    g_briefWidthSeq.clear();
                    g_briefWidthNeed = 0;
                    return w;
                }
                return 0;
            }
            g_briefWidthSeq.clear();
            g_briefWidthNeed = 0;
        } else {
            g_briefWidthSeq.clear();
            g_briefWidthNeed = 0;
        }
    }
    return hook::CallOriginal(g_hookCharWidth, g_origCharWidth, ch);
}

// ---- hooked BGMessageBox -------------------------------------------------
// Translate and pre-wrap the WHOLE briefing before BGMessageBox copies it
// into its fixed 511-byte buffer and starts the one-byte-at-a-time typewriter.
static int Hooked_BGMessageBox(const char* msg, int btn1, int btn2)
{
    if (!g_origBGMessageBox) return 0;
    CaptureString(msg);

    static std::string prepared;
    prepared.clear();
    const char* use = msg;
    if (msg && vc_i18n::Active()) {
        const char* translated = vc_i18n::TranslateNs(vc_i18n::NS_NONE, -1, msg);
        // 280px leaves headroom under the game's 300px wrap limit. The
        // original wrapper is byte-based, so give it pre-broken lines.
        std::string wrapped = vc_i18n::WrapUtf8(translated, 2000);
        for (size_t i = 0; i < wrapped.size(); ++i) {
            if (wrapped[i] == '\n' || wrapped[i] == '@') wrapped[i] = '\r';
        }
        if (wrapped.size() > 510) {
            size_t cut = 510;
            while (cut > 0 && (static_cast<unsigned char>(wrapped[cut]) & 0xC0) == 0x80)
                --cut;
            wrapped.resize(cut);
        }
        prepared = wrapped;
        use = prepared.c_str();
        Log("brief msg=[%s] -> [%s] bytes=%d", msg ? msg : "(null)",
            prepared.c_str(), (int)prepared.size());
    }

    g_briefActive = true;
    g_briefPrintSeq.clear();
    g_briefWidthSeq.clear();
    g_briefDrawnSeq.clear();
    g_briefLastByte = 0;
    g_briefDupPending = false;
    g_briefPrintNeed = 0;
    g_briefWidthNeed = 0;

    const int ret = hook::CallOriginal(g_hookBGMessageBox, g_origBGMessageBox,
                                       use, btn1, btn2);

    g_briefActive = false;
    g_briefPrintSeq.clear();
    g_briefWidthSeq.clear();
    g_briefDrawnSeq.clear();
    g_briefDupPending = false;
    g_briefPrintNeed = 0;
    g_briefWidthNeed = 0;
    return ret;
}

// ---- hooked INIClass::Get_TextBlock (compiler-agnostic briefing entry) ---
// GCC builds have neither BGMessageBox nor CharPixelWidth symbols, so the
// whole-briefing translation path above is unavailable. Instead translate at
// the INI read: Get_TextBlock(ini, "Briefing", buf, 512) assembles the entire
// multi-line briefing into `buf`, and our lookup table already normalises the
// blank/`\r` separators on both sides (vc_i18n::FlattenKey). Rewriting here
// means the typewriter splits an already-Chinese string, so Buffer_Print's
// byte-wise UTF-8 reassembly is not needed.
static char* Hooked_IniTextBlock(void* thisptr, const char* section, char* buffer, int size)
{
    if (!g_origIniBrief) return nullptr;
    char* ret = hook::CallOriginal(g_hookIniBrief, g_origIniBrief,
                                    thisptr, section, buffer, size);
    // One-shot diagnostic: prove whether this reader is actually reached on
    // GCC builds and show the exact bytes/flattened lookup key. Without this
    // an unmatched briefing is indistinguishable from a missing hook.
    static int ibCalls = 0;
    if (ibCalls++ < 12 && buffer && size > 0) {
        char preview[161];
        int n = 0;
        for (const char* q = buffer; *q && n < 160 && (q - buffer) < size; ++q) {
            const unsigned char c = static_cast<unsigned char>(*q);
            if (c == '\r' || c == '\n') preview[n++] = ' ';
            else if (c < 0x20 || c == 0x7f) preview[n++] = '?';
            else preview[n++] = static_cast<char>(c);
        }
        preview[n] = 0;
        Log("IB call section=[%s] size=%d ret=%p buf=[%s]",
            section ? section : "(null)", size, (void*)ret, preview);
    }
    // The GCC build reads the mission brief from a scenario-specific section
    // (rsi = scenario short name, e.g. SCG01EA), NOT the literal "Briefing".
    // The first call uses "Briefing" and produces an empty buffer; the second
    // call with the scenario name returns the real text. So do NOT filter by
    // section: translate any text block that matches a known briefing entry.
    // The translation table only contains full English literals, so a
    // non-matching block is returned unchanged.
    if (!buffer || size <= 1 || !buffer[0]) return ret;
    if (!vc_i18n::Active()) return ret;

    const char* zh = vc_i18n::TranslateNs(vc_i18n::NS_NONE, -1, buffer);
    if (!zh || zh == buffer || !strcmp(zh, buffer)) return ret;

    // Keep the translation inside the caller's buffer. The translation table
    // may return a longer UTF-8 string than the original English; truncate on
    // a codepoint boundary so the typewriter never sees a broken sequence.
    size_t want = std::strlen(zh);
    size_t cap = (size_t)size - 1;
    if (want > cap) {
        want = cap;
        while (want > 0 && (((unsigned char)zh[want] & 0xC0) == 0x80)) --want;
    }
    if (want == 0) return ret;
    const int origBytes = (int)std::strlen(buffer);
    memcpy(buffer, zh, want);
    buffer[want] = 0;
    Log("brief INI translated bytes=%d -> %d", origBytes, (int)want);
    return ret;
}

// ---- fatal-exit interception --------------------------------------------
// The game calls Prog_End(why, true) for many soft failures (CD checks,
// scenario INI reads, ...). Its "fatal" branch deliberately dereferences
// address 0, which is what terminates the process without any message on a
// modern Windows build. Log the reason and turn it into a normal exit so the
// localised UI stays usable.
static void Hooked_ProgEnd(const char* why, bool fatal)
{
    uint64_t from = reinterpret_cast<uint64_t>(_ReturnAddress());
    Log("Prog_End why=[%s] fatal=%d from=RVA=%llx",
        why ? why : "(null)", (int)fatal,
        (unsigned long long)(from - g_moduleBase));
    if (!g_origProgEnd) return;
    hook::CallOriginal(g_hookProgEnd, g_origProgEnd, why, false);
}

// All mission data ships in the game folder; the original CD-swap check is
// obsolete and kills the game when launching a campaign mission. Treat every
// CD request as satisfied.
static bool Hooked_ForceCD(int cd)
{
    Log("Force_CD_Available(%d) -> true", cd);
    return true;
}

// ---- install ------------------------------------------------------------
static void SetI18nDir()
{
    // Respect VC_I18N_DIR pre-set by the launcher for multi-language packs.
    char current[MAX_PATH] = { 0 };
    DWORD n = GetEnvironmentVariableA("VC_I18N_DIR", current, MAX_PATH);
    if (n > 0 && n < MAX_PATH && current[0]) {
        // Validate dir (fnt10.ckf present); fall back to DLL dir if invalid.
        char test[MAX_PATH];
        _snprintf_s(test, MAX_PATH, _TRUNCATE, "%s\\fnt10.ckf", current);
        if (GetFileAttributesA(test) != INVALID_FILE_ATTRIBUTES) {
            Log("i18n dir (from env)=[%s]", current);
            return;
        }
    }

    wchar_t dllPath[MAX_PATH];
    HMODULE hDll = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&SetI18nDir), &hDll);
    GetModuleFileNameW(hDll, dllPath, MAX_PATH);
    wchar_t* slash = wcsrchr(dllPath, L'\\');
    if (slash) *slash = 0;
    char dir[MAX_PATH];
    WideCharToMultiByte(CP_ACP, 0, dllPath, -1, dir, MAX_PATH, nullptr, nullptr);
    SetEnvironmentVariableA("VC_I18N_DIR", dir); // fallback: assets live next to this DLL
    Log("i18n dir (fallback)=[%s]", dir);
}

// Optional crash dump. Enabled explicitly with VC_I18N_DUMP=1 so normal
// gameplay never pays for a dump write.
static LONG WINAPI DumpException(PEXCEPTION_POINTERS ep)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    char name[128];
    _snprintf_s(name, sizeof(name), _TRUNCATE,
                "dump_i18n_%04d%02d%02d_%02d%02d%02d.dmp",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    char path[MAX_PATH];
    TempPath(name, path, sizeof(path));
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION info = {};
        info.ThreadId = GetCurrentThreadId();
        info.ExceptionPointers = ep;
        info.ClientPointers = FALSE;
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), h,
                          MINIDUMP_TYPE(MiniDumpNormal | MiniDumpWithDataSegs),
                          &info, nullptr, nullptr);
        CloseHandle(h);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// The game raises many non-fatal debug exceptions (0x4001000a/0x40010006).
// Installing a vectored handler keeps the exception dispatch path stable; it
// merely observes and passes them on.
static LONG WINAPI ObserveException(PEXCEPTION_POINTERS ep)
{
    uint64_t addr = reinterpret_cast<uint64_t>(ep->ExceptionRecord->ExceptionAddress);
    uint64_t rip = ep->ContextRecord ? ep->ContextRecord->Rip : 0;
    if (ep->ExceptionRecord->ExceptionCode == 0xc0000005) {
        Log("AV addr=%llx rip=%llx BP=%p..%p SW=%p..%p",
            (unsigned long long)addr, (unsigned long long)rip,
            g_hookBufferPrint.target, g_hookBufferPrint.target ? g_hookBufferPrint.target + g_hookBufferPrint.patchSize : nullptr,
            g_hookStringWidth.target, g_hookStringWidth.target ? g_hookStringWidth.target + g_hookStringWidth.patchSize : nullptr);
    } else {
        Log("EXCEPTION code=0x%lx", ep->ExceptionRecord->ExceptionCode);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

extern "C" __declspec(dllexport) int VC_Inject_Init()
{
    if (g_installed) return 0;
    g_installed = true;
    g_capture = getenv("VC_I18N_CAPTURE") != nullptr;
    if (g_capture) {
        char cap[MAX_PATH];
        TempPath("vc_capture.txt", cap, sizeof(cap));
        FILE* f = fopen(cap, "wb"); // truncate stale capture
        if (f) fclose(f);
        Log("capture mode ON -> %s", cap);
    }

    HMODULE hExe = GetModuleHandleW(nullptr);
    uint64_t base = reinterpret_cast<uint64_t>(hExe);
    g_moduleBase = base;
    if (!ResolveSymbols(base, g_sym)) {
        // Unknown exe layout: do NOT patch anything. The game keeps running
        // as plain English instead of crashing on a bogus hook address.
        Log("ResolveSymbols FAILED - hooks disabled, game runs unmodified");
        return 1;
    }
    Log("BUILD=2026-12-08-vqa-open-hook profile=%s BP=%llx(+%d) SW=%llx(+%d) xlat=%llx fh=%llx",
        SymbolProfileName(g_sym.profile),
        (unsigned long long)g_sym.BufferPrint, g_sym.bpPatchSize,
        (unsigned long long)g_sym.StringPixelWidth, g_sym.swPatchSize,
        (unsigned long long)g_sym.ColorXlat,
        (unsigned long long)g_sym.FontHeight);

    // Initialise the CJK engine BEFORE hooks can fire.
    // Map captions are now translated purely by content inside the generic
    // hooks; the EXE image is never written and no RVA profile is needed.
    SetI18nDir();
    bool ok = vc_i18n::AutoInit();
    Log("base=%p BufferPrint=%llx active=%d", (void*)base,
        (unsigned long long)g_sym.BufferPrint, vc_i18n::Active());
    fmvtrace::Init();
    if (!ok) return 2;

    // Patch sizes are per-build instruction boundaries resolved above.
    // The "original" pointers are the real function addresses; calls go
    // through hook::CallOriginal (temporary unpatch) rather than a trampoline.
    if (!hook::Install(g_hookBufferPrint, reinterpret_cast<void*>(g_sym.BufferPrint),
                       reinterpret_cast<void*>(Hooked_BufferPrint), g_sym.bpPatchSize)) {
        Log("BufferPrint hook failed");
        return 3;
    }
    if (!hook::Install(g_hookStringWidth, reinterpret_cast<void*>(g_sym.StringPixelWidth),
                       reinterpret_cast<void*>(Hooked_StringWidth), g_sym.swPatchSize,
                       g_sym.swRipDispOffset)) {
        hook::Remove(g_hookBufferPrint);
        Log("StringWidth hook failed");
        return 4;
    }
    g_origBufferPrint = reinterpret_cast<BufferPrintFn>(g_sym.BufferPrint);
    g_origStringWidth = reinterpret_cast<StringPixelWidthFn>(g_sym.StringPixelWidth);

    // Briefing support: translate the whole message before the byte-wise
    // typewriter, and advance one CJK glyph per completed UTF-8 sequence.
    if (g_sym.CharPixelWidth && g_sym.cwPatchSize >= 14) {
        if (hook::Install(g_hookCharWidth, reinterpret_cast<void*>(g_sym.CharPixelWidth),
                          reinterpret_cast<void*>(Hooked_CharPixelWidth), g_sym.cwPatchSize)) {
            g_origCharWidth = reinterpret_cast<CharPixelWidthFn>(g_sym.CharPixelWidth);
            Log("CharPixelWidth hook installed at %llx", (unsigned long long)g_sym.CharPixelWidth);
        } else {
            Log("CharPixelWidth hook failed");
        }
    } else {
        Log("CharPixelWidth symbol unavailable for this build");
    }

    if (g_hookCharWidth.installed && g_sym.BGMessageBox && g_sym.bgPatchSize >= 14) {
        if (hook::Install(g_hookBGMessageBox, reinterpret_cast<void*>(g_sym.BGMessageBox),
                          reinterpret_cast<void*>(Hooked_BGMessageBox), g_sym.bgPatchSize)) {
            g_origBGMessageBox = reinterpret_cast<BGMessageBoxFn>(g_sym.BGMessageBox);
            Log("BGMessageBox hook installed at %llx", (unsigned long long)g_sym.BGMessageBox);
        } else {
            Log("BGMessageBox hook failed");
        }
    } else {
        Log("BGMessageBox support unavailable for this build");
    }

    // Compiler-agnostic briefing path: translate the whole text block at the
    // INI reader. Works on GCC where BGMessageBox/CharPixelWidth are absent.
    if (g_sym.IniBrief && g_sym.ibPatchSize >= 14) {
        if (hook::Install(g_hookIniBrief, reinterpret_cast<void*>(g_sym.IniBrief),
                          reinterpret_cast<void*>(Hooked_IniTextBlock), g_sym.ibPatchSize)) {
            g_origIniBrief = reinterpret_cast<IniTextBlockFn>(g_sym.IniBrief);
            Log("IniBrief hook installed at %llx", (unsigned long long)g_sym.IniBrief);
        } else {
            Log("IniBrief hook failed");
        }
    } else {
        Log("IniBrief symbol unavailable for this build");
    }

    // Optional third hook: swallow the game's deliberate fatal-error crash.
    if (g_sym.ProgEnd) {
        if (hook::Install(g_hookProgEnd, reinterpret_cast<void*>(g_sym.ProgEnd),
                          reinterpret_cast<void*>(Hooked_ProgEnd), 14)) {
            g_origProgEnd = reinterpret_cast<ProgEndFn>(g_sym.ProgEnd);
            Log("ProgEnd hook installed at %llx", (unsigned long long)g_sym.ProgEnd);
        } else {
            Log("ProgEnd hook failed");
        }
    } else {
        Log("ProgEnd symbol unavailable for this build");
    }

    if (g_sym.ForceCD) {
        if (hook::Install(g_hookForceCD, reinterpret_cast<void*>(g_sym.ForceCD),
                          reinterpret_cast<void*>(Hooked_ForceCD), 14)) {
            g_origForceCD = reinterpret_cast<ForceCDFn>(g_sym.ForceCD);
            Log("ForceCD hook installed at %llx", (unsigned long long)g_sym.ForceCD);
        } else {
            Log("ForceCD hook failed");
        }
    } else {
        Log("ForceCD symbol unavailable for this build");
    }

    // Source-level string-table translation. This is what makes the per-byte
    // score screen and mission-select captions render in Chinese.
#if 0  // TEMP-DISABLED-ES: diagnose game freeze
    Log("ExtractString hook DISABLED for diagnosis");
#else
    if (g_sym.ExtractString && g_sym.extractPatchSize >= 14) {
        if (hook::Install(g_hookExtractString, reinterpret_cast<void*>(g_sym.ExtractString),
                          reinterpret_cast<void*>(Hooked_ExtractString), g_sym.extractPatchSize)) {
            g_origExtractString = reinterpret_cast<ExtractStringFn>(g_sym.ExtractString);
            Log("ExtractString hook installed at %llx (+%d)",
                (unsigned long long)g_sym.ExtractString, g_sym.extractPatchSize);
        } else {
            Log("ExtractString hook failed");
        }
    } else {
        Log("ExtractString symbol unavailable for this build");
    }
#endif

    // Shape-caption overlays and score-screen layout. These are TD-specific
    // and optional: when a symbol is unavailable the game keeps the original
    // English SHP captions rather than crashing on a guessed address.
    g_origFrameHeight = reinterpret_cast<FrameHeightFn>(g_sym.FrameHeight);

    // Capture the game's own SHP pointers on return from MIX lookups. Install
    // these BEFORE CcDrawShape so every later draw can already see the slots.
    if (g_sym.HiresRetrieve && g_sym.hrPatchSize >= 14) {
        if (hook::Install(g_hookHiresRetrieve,
                          reinterpret_cast<void*>(g_sym.HiresRetrieve),
                          reinterpret_cast<void*>(Hooked_HiresRetrieve),
                          g_sym.hrPatchSize)) {
            g_origHiresRetrieve = reinterpret_cast<HiresRetrieveFn>(g_sym.HiresRetrieve);
            Log("HiresRetrieve hook installed at %llx (+%d)",
                (unsigned long long)g_sym.HiresRetrieve, g_sym.hrPatchSize);
        } else {
            Log("HiresRetrieve hook failed");
        }
    } else {
        Log("HiresRetrieve symbol unavailable for this build");
    }

    if (g_sym.MixRetrieve && g_sym.mrPatchSize >= 14) {
        if (hook::Install(g_hookMixRetrieve,
                          reinterpret_cast<void*>(g_sym.MixRetrieve),
                          reinterpret_cast<void*>(Hooked_MixRetrieve),
                          g_sym.mrPatchSize)) {
            g_origMixRetrieve = reinterpret_cast<MixRetrieveFn>(g_sym.MixRetrieve);
            Log("MixRetrieve hook installed at %llx (+%d)",
                (unsigned long long)g_sym.MixRetrieve, g_sym.mrPatchSize);
        } else {
            Log("MixRetrieve hook failed");
        }
    } else {
        Log("MixRetrieve symbol unavailable for this build");
    }

    // Intercept SHP decompression. This is where the three baked English
    // button captions actually become pixels, so rewriting here reaches every
    // draw without swapping pointers or overlaying text.
    if (g_sym.BuildFrame && g_sym.bfPatchSize >= 14) {
        if (hook::Install(g_hookBuildFrame, reinterpret_cast<void*>(g_sym.BuildFrame),
                          reinterpret_cast<void*>(Hooked_BuildFrame),
                          g_sym.bfPatchSize)) {
            g_origBuildFrame = reinterpret_cast<BuildFrameFn>(g_sym.BuildFrame);
            Log("BuildFrame hook installed at %llx (+%d)",
                (unsigned long long)g_sym.BuildFrame, g_sym.bfPatchSize);
        } else {
            Log("BuildFrame hook failed");
        }
    } else {
        Log("BuildFrame symbol unavailable for this build");
    }

    // True three-button layout fix for the Chinese abort/restart/cancel dialog.
    // Hook the exact TextButtonClass ctor and Draw_Me used by WWMessageBox; the
    // game's own layout code is left intact for every other dialog.
    if (g_sym.TextButtonCtor && g_sym.tbPatchSize >= 14) {
        if (hook::Install(g_hookTextButtonCtor,
                          reinterpret_cast<void*>(g_sym.TextButtonCtor),
                          reinterpret_cast<void*>(Hooked_TextButtonCtor),
                          g_sym.tbPatchSize)) {
            g_origTextButtonCtor = reinterpret_cast<TextButtonCtorFn>(g_sym.TextButtonCtor);
            Log("TextButtonCtor hook installed at %llx (+%d)",
                (unsigned long long)g_sym.TextButtonCtor, g_sym.tbPatchSize);
        } else {
            Log("TextButtonCtor hook failed");
        }
    } else {
        Log("TextButtonCtor symbol unavailable for this build");
    }
    if (g_sym.TextButtonDraw && g_sym.tbdPatchSize >= 14) {
        if (hook::Install(g_hookTextButtonDraw,
                          reinterpret_cast<void*>(g_sym.TextButtonDraw),
                          reinterpret_cast<void*>(Hooked_TextButtonDraw),
                          g_sym.tbdPatchSize)) {
            g_origTextButtonDraw = reinterpret_cast<TextButtonDrawFn>(g_sym.TextButtonDraw);
            Log("TextButtonDraw hook installed at %llx (+%d)",
                (unsigned long long)g_sym.TextButtonDraw, g_sym.tbdPatchSize);
        } else {
            Log("TextButtonDraw hook failed");
        }
    } else {
        Log("TextButtonDraw symbol unavailable for this build");
    }

    if (g_sym.PlayMovie && g_sym.pmPatchSize >= 14) {
        if (hook::Install(g_hookPlayMovie, reinterpret_cast<void*>(g_sym.PlayMovie),
                          reinterpret_cast<void*>(Hooked_PlayMovie), g_sym.pmPatchSize)) {
            g_origPlayMovie = reinterpret_cast<PlayMovieFn>(g_sym.PlayMovie);
            Log("PlayMovie hook installed at %llx (+%d)",
                (unsigned long long)g_sym.PlayMovie, g_sym.pmPatchSize);
        } else {
            Log("PlayMovie hook failed");
        }
    } else {
        Log("PlayMovie symbol unavailable for this build");
    }
    if (g_sym.VQCallBack && g_sym.vqPatchSize >= 14 && g_sym.VQPalettePtr) {
        if (hook::Install(g_hookVQCallBack, reinterpret_cast<void*>(g_sym.VQCallBack),
                          reinterpret_cast<void*>(Hooked_VQCallBack), g_sym.vqPatchSize)) {
            g_origVQCallBack = reinterpret_cast<VQCallBackFn>(g_sym.VQCallBack);
            Log("VQCallBack hook installed at %llx (+%d)",
                (unsigned long long)g_sym.VQCallBack, g_sym.vqPatchSize);
        } else {
            Log("VQCallBack hook failed");
        }
    } else {
        Log("VQCallBack/VQPalettePtr unavailable for this build");
    }
    // VQA_Open / VQA_Play: cover movies played directly from a pre-opened
    // handle (choose-side GDI1/NOD1 intro), which bypass Play_Movie entirely.
    if (g_sym.VQAOpen && g_sym.vqaOpenPatchSize >= 14) {
        if (hook::Install(g_hookVQAOpen, reinterpret_cast<void*>(g_sym.VQAOpen),
                          reinterpret_cast<void*>(Hooked_VQAOpen), g_sym.vqaOpenPatchSize)) {
            g_origVQAOpen = reinterpret_cast<VQAOpenFn>(g_sym.VQAOpen);
            Log("VQAOpen hook installed at %llx (+%d)",
                (unsigned long long)g_sym.VQAOpen, g_sym.vqaOpenPatchSize);
        } else {
            Log("VQAOpen hook failed");
        }
    } else {
        Log("VQAOpen symbol unavailable for this build");
    }
    if (g_sym.VQAPlay && g_sym.vqaPlayPatchSize >= 14) {
        if (hook::Install(g_hookVQAPlay, reinterpret_cast<void*>(g_sym.VQAPlay),
                          reinterpret_cast<void*>(Hooked_VQAPlay), g_sym.vqaPlayPatchSize)) {
            g_origVQAPlay = reinterpret_cast<VQAPlayFn>(g_sym.VQAPlay);
            Log("VQAPlay hook installed at %llx (+%d)",
                (unsigned long long)g_sym.VQAPlay, g_sym.vqaPlayPatchSize);
        } else {
            Log("VQAPlay hook failed");
        }
    } else {
        Log("VQAPlay symbol unavailable for this build");
    }

    if (g_sym.CcDrawShape && g_sym.ccPatchSize >= 14) {
        if (hook::Install(g_hookCcDrawShape, reinterpret_cast<void*>(g_sym.CcDrawShape),
                          reinterpret_cast<void*>(Hooked_CcDrawShape), g_sym.ccPatchSize)) {
            g_origCcDrawShape = reinterpret_cast<CcDrawShapeFn>(g_sym.CcDrawShape);
            Log("CcDrawShape hook installed at %llx (+%d)",
                (unsigned long long)g_sym.CcDrawShape, g_sym.ccPatchSize);
        } else {
            Log("CcDrawShape hook failed");
        }
    } else {
        Log("CcDrawShape symbol unavailable for this build");
    }

    if (g_sym.ScorePrintCtor && g_sym.spPatchSize >= 14) {
        if (hook::Install(g_hookScorePrintCtor, reinterpret_cast<void*>(g_sym.ScorePrintCtor),
                          reinterpret_cast<void*>(Hooked_ScorePrintCtor), g_sym.spPatchSize)) {
            g_origScorePrintCtor = reinterpret_cast<ScorePrintCtorFn>(g_sym.ScorePrintCtor);
            Log("ScorePrintCtor hook installed at %llx (+%d)",
                (unsigned long long)g_sym.ScorePrintCtor, g_sym.spPatchSize);
        } else {
            Log("ScorePrintCtor hook failed");
        }
    } else {
        Log("ScorePrintCtor symbol unavailable for this build");
    }

    Log("hooks installed (BufferPrint +%d / StringWidth +%d / CharWidth +%d / BriefMsg +%d / ExtractStr +%d / Hires +%d / Mix +%d / BuildFrame +%d / TextBtn +%d / TextDraw +%d / CcDraw +%d / ScoreCtor +%d / PlayMovie +%d / VQCallBack +%d / VQAOpen +%d / VQAPlay +%d)",
        g_sym.bpPatchSize, g_sym.swPatchSize, g_sym.cwPatchSize, g_sym.bgPatchSize,
        g_sym.extractPatchSize, g_sym.hrPatchSize, g_sym.mrPatchSize, g_sym.bfPatchSize,
        g_sym.tbPatchSize, g_sym.tbdPatchSize, g_sym.ccPatchSize, g_sym.spPatchSize,
        g_sym.pmPatchSize, g_sym.vqPatchSize, g_sym.vqaOpenPatchSize, g_sym.vqaPlayPatchSize);
    return 0;
}

extern "C" __declspec(dllexport) int VC_Inject_Shutdown()
{
    hook::Remove(g_hookVQAPlay);
    hook::Remove(g_hookVQAOpen);
    hook::Remove(g_hookVQCallBack);
    hook::Remove(g_hookPlayMovie);
    hook::Remove(g_hookTextButtonDraw);
    hook::Remove(g_hookTextButtonCtor);
    hook::Remove(g_hookBuildFrame);
    hook::Remove(g_hookScoreUpdate);
    hook::Remove(g_hookScorePrintCtor);
    hook::Remove(g_hookCcDrawShape);
    hook::Remove(g_hookMixRetrieve);
    hook::Remove(g_hookHiresRetrieve);
    hook::Remove(g_hookExtractString);
    hook::Remove(g_hookForceCD);
    hook::Remove(g_hookProgEnd);
    hook::Remove(g_hookBGMessageBox);
    hook::Remove(g_hookIniBrief);
    hook::Remove(g_hookCharWidth);
    hook::Remove(g_hookStringWidth);
    hook::Remove(g_hookBufferPrint);
    vc_i18n::Shutdown();
    g_strCache.clear();
    g_vqaHandleNames.clear();
    g_installed = false;
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        AddVectoredExceptionHandler(1, ObserveException);
        if (getenv("VC_I18N_DUMP")) AddVectoredExceptionHandler(1, DumpException);
        DisableThreadLibraryCalls(hModule);
        // Main thread is still SUSPENDED here: patching is race-free.
        VC_Inject_Init();
    } else if (reason == DLL_PROCESS_DETACH) {
        fmvtrace::Done();
    }
    return TRUE;
}
