// Vanilla-Conquer optional CJK localisation layer.
// See vc_i18n.h for the design and third-party notices.

#include "vc_i18n.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace vc_i18n {

namespace {

// Optional lookup-chain trace. Enabled only when VC_I18N_LOG=DEBUG; writes one
// line per distinct english key showing which canonicalisation level matched
// (or MISS), so a broken table key is diagnosable without a debugger. Each key
// is logged once to keep a long game session's log readable. Kept in the
// engine layer (no Windows headers) to stay portable across MSVC/GCC builds.
static void TraceLookup(const char* level, const char* english, const char* zh)
{
    static const char* dbg = std::getenv("VC_I18N_LOG");
    if (!dbg || std::strcmp(dbg, "DEBUG") != 0) return;
    static std::unordered_map<std::string, int> seen;
    if (english && seen.find(english) != seen.end()) return;
    if (english) seen[english] = 1;
    FILE* f = std::fopen("vc_translate_trace.log", "a");
    if (!f) return;
    std::fprintf(f, "%s\t[%s]\t->\t[%s]\n", level,
                 english ? english : "", zh ? zh : "<MISS>");
    std::fclose(f);
}

// Bitmap CJK fonts, sorted by cell height. SelectFont() picks the one that
// fits inside the legacy .FNT cell the game's layout was designed around.
std::vector<CKFFont> g_fonts;
size_t g_font_slot = 0;
int g_legacy_height = 0;
CKFFont& CurFont()
{
    static CKFFont empty;
    if (g_font_slot >= g_fonts.size()) {
        return empty;
    }
    return g_fonts[g_font_slot];
}

// Candidate file names, small to large. fnt8/fnt9 are for the 8-pixel metal
// tab buttons; the generated set (fnt10..fnt20) covers normal UI text. The
// older fnt12r/fnt16r names stay supported so an existing install keeps
// working after an upgrade.
const char* kFontFiles[] = {"fnt8.ckf",
                            "fnt9.ckf",
                            "fnt10.ckf",
                            "fnt11.ckf",
                            "fnt12.ckf",
                            "fnt13.ckf",
                            "fnt14.ckf",
                            "fnt15.ckf",
                            "fnt16.ckf",
                            "fnt17.ckf",
                            "fnt20.ckf",
                            // True 32px face, selected ONLY for the VCR
                            // mission-end banner via SelectFace(32). Sorted
                            // to the top of g_fonts by LineHeight after load.
                            "fnt32.ckf",
                            "fnt10ro.ckf",
                            "fnt12r.ckf",
                            "fnt12ro.ckf",
                            "fnt16r.ckf",
                            "fnt16ro.ckf"};

// String-table ids are game-specific. Only the TD map is loaded; the second
// map is kept empty for call compatibility. English-literal lookups are shared.
std::unordered_map<int, std::string> g_by_id[2];
std::unordered_map<std::string, std::string> g_by_text;
// Last-resort ASCII case-folded view of g_by_text. Kept in a separate map so
// the exact-match chain in TranslateNs is never altered (zero regression).
// A fold that maps to more than one distinct translation is disabled by
// storing an empty value, so a loose hit can never pick the wrong meaning.
std::unordered_map<std::string, std::string> g_by_text_fold;
bool g_active = false;
int g_init_attempts = 0;

struct Subtitle
{
    double start;
    double end;
    std::string text;
};
std::vector<Subtitle> g_subtitles;
std::string g_subtitle_current;

// FMV subtitle cue with REAL voice timestamps from a standard SRT file.
// start/end are seconds from movie start (SRT HH:MM:SS,mmm). The VQA callback
// only supplies a frame index, so FmvSubtitleAt converts frame -> seconds
// with FMV_SUBTITLE_FPS before matching.
static const double FMV_SUBTITLE_FPS = 15.0;
struct FmvCue
{
    double start;
    double end;
    std::string text;
};
std::unordered_map<std::string, std::vector<FmvCue> > g_fmvTable;
std::string g_fmvCurrentMovie;
std::string g_fmvCurrentText;

static std::string NormalizeMovieName(const char* name)
{
    if (!name || !*name) return std::string();
    std::string s(name);
    size_t slash = s.find_last_of("/\\");
    if (slash != std::string::npos) s.erase(0, slash + 1);
    size_t dot = s.find_last_of('.');
    if (dot != std::string::npos) s.erase(dot);
    for (size_t i = 0; i < s.size(); ++i)
        s[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    return s;
}

/*
**	Ink override. -1 means "let Buffer_Print work the colour out of the ramp";
**	anything else is the palette index a one bit CJK glyph must be painted in.
*/
int g_ink = -1;

/*
**	Face override in pixels; 0 means "derive it from the installed .FNT". See
**	SetFacePx() in the header.
*/
int g_face_px = 0;

/*
**	Integer glyph zoom for the VCR "MISSION ACCOMPLISHED" banner. The Latin
**	VCR font is ~32px tall but the largest .ckf face is ~20px, so the banner
**	was rendered far smaller than the original English. 1 = normal, N = each
**	1-bit stroke pixel becomes an NxN block (nearest neighbour, stays crisp).
*/
int g_glyph_scale = 1;

bool IsAscii(const char* s)
{
    if (!s) {
        return false;
    }
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        if (*p >= 0x80) {
            return false;
        }
    }
    return true;
}

bool FileExists(const std::string& path)
{
    std::ifstream fi(path.c_str(), std::ios::binary);
    return fi.good();
}

uint32_t Hex4(const char* p)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') {
            v |= static_cast<uint32_t>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            v |= static_cast<uint32_t>(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            v |= static_cast<uint32_t>(c - 'A' + 10);
        } else {
            return 0xFFFFFFFFu;
        }
    }
    return v;
}

void AppendUtf8(std::string& out, uint32_t cp)
{
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

void SkipWs(const char*& p, const char* end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        ++p;
    }
}

// Reads a JSON string literal, decoding escapes (including \uXXXX and
// surrogate pairs) into UTF-8. Leaves `p` just past the closing quote.
bool JsonString(const char*& p, const char* end, std::string& out)
{
    if (p >= end || *p != '"') {
        return false;
    }
    ++p;
    out.clear();
    while (p < end) {
        const unsigned char c = static_cast<unsigned char>(*p++);
        if (c == '"') {
            return true;
        }
        if (c != '\\') {
            out += static_cast<char>(c);
            continue;
        }
        if (p >= end) {
            return false;
        }
        const char e = *p++;
        switch (e) {
        case '"':
            out += '"';
            break;
        case '\\':
            out += '\\';
            break;
        case '/':
            out += '/';
            break;
        case 'b':
            out += '\b';
            break;
        case 'f':
            out += '\f';
            break;
        case 'n':
            out += '\n';
            break;
        case 'r':
            out += '\r';
            break;
        case 't':
            out += '\t';
            break;
        case 'u': {
            if (p + 4 > end) {
                return false;
            }
            uint32_t cp = Hex4(p);
            p += 4;
            if (cp == 0xFFFFFFFFu) {
                return false;
            }
            if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= end && p[0] == '\\' && p[1] == 'u') {
                const uint32_t low = Hex4(p + 2);
                if (low >= 0xDC00 && low <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    p += 6;
                }
            }
            AppendUtf8(out, cp);
            break;
        }
        default:
            out += e;
            break;
        }
    }
    return false;
}

void JsonSkipValue(const char*& p, const char* end)
{
    SkipWs(p, end);
    if (p >= end) {
        return;
    }
    if (*p == '"') {
        std::string tmp;
        JsonString(p, end, tmp);
        return;
    }
    int depth = 0;
    while (p < end) {
        const char c = *p++;
        if (c == '{' || c == '[') {
            ++depth;
        } else if (c == '}' || c == ']') {
            if (depth == 0) {
                --p;
                return;
            }
            --depth;
            if (depth == 0) {
                return;
            }
        } else if (c == ',' && depth == 0) {
            --p;
            return;
        }
    }
}

// SUN_I18N_Assets ships local.json as {"<group>": {"props": {...},
// "trans": {"English": "中文", ...}}}. Collect every `trans` object so the
// file can be dropped in unchanged.
size_t LoadJson(const std::string& path, std::unordered_map<std::string, std::string>& out)
{
    std::ifstream fi(path.c_str(), std::ios::binary);
    if (!fi) {
        return 0;
    }
    std::string src((std::istreambuf_iterator<char>(fi)), std::istreambuf_iterator<char>());
    const char* p = src.c_str();
    const char* end = p + src.size();
    const size_t before = out.size();

    while (p < end) {
        if (*p != '"') {
            ++p;
            continue;
        }
        const char* save = p;
        std::string key;
        if (!JsonString(p, end, key)) {
            p = save + 1;
            continue;
        }
        if (key != "trans") {
            continue;
        }
        SkipWs(p, end);
        if (p >= end || *p++ != ':') {
            continue;
        }
        SkipWs(p, end);
        if (p >= end || *p++ != '{') {
            continue;
        }
        while (p < end) {
            SkipWs(p, end);
            if (p >= end || *p == '}') {
                if (p < end) {
                    ++p;
                }
                break;
            }
            if (*p != '"') {
                break;
            }
            std::string k;
            if (!JsonString(p, end, k)) {
                break;
            }
            SkipWs(p, end);
            if (p >= end || *p++ != ':') {
                break;
            }
            SkipWs(p, end);
            if (p < end && *p == '"') {
                std::string v;
                if (!JsonString(p, end, v)) {
                    break;
                }
                if (!k.empty() && !v.empty()) {
                    out[k] = v;
                }
            } else {
                JsonSkipValue(p, end);
            }
            SkipWs(p, end);
            if (p < end && *p == ',') {
                ++p;
                continue;
            }
            if (p < end && *p == '}') {
                ++p;
            }
            break;
        }
        if (p <= save) {
            p = save + 1;
        }
    }
    return out.size() - before;
}

// TSV fields are one physical line each, so control characters are written as
// \r, \n, \t and \\ escapes. Mission briefings need this: the game feeds the
// blitter a single string whose paragraphs are separated by bare '\r'.
std::string UnescapeTsv(const std::string& in)
{
    if (in.find('\\') == std::string::npos) {
        return in;
    }
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] != '\\' || (i + 1) >= in.size()) {
            out += in[i];
            continue;
        }
        const char e = in[++i];
        switch (e) {
        case 'r':
            out += '\r';
            break;
        case 'n':
            out += '\n';
            break;
        case 't':
            out += '\t';
            break;
        case '\\':
            out += '\\';
            break;
        default:
            out += '\\';
            out += e;
            break;
        }
    }
    return out;
}

/*
**	Key canonicaliser. Multi-line text reaches us straight out of an INI/MIX text
**	block, so the very same briefing can arrive with "\r", "\n" or "\r\n" as the
**	separator depending on who read it (scenario parser, save file, dialog
**	wrapper). Trailing blank lines and spaces are dropped for the same reason.
**	Both sides of the lookup go through this so the table keeps matching no
**	matter which code path produced the string.
*/
std::string NormalizeKey(const std::string& in)
{
    std::string out;
    out.reserve(in.size());
    size_t i = 0;
    while (i < in.size()) {
        const char c = in[i];
        if (c == '\r' || c == '\n') {
            while ((i + 1) < in.size() && (in[i + 1] == '\r' || in[i + 1] == '\n')) {
                ++i;
            }
            out += '\r';
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t') {
            // Blanks at the end of a line are padding from the INI writer; the
            // reader may or may not keep them, so drop them on both sides.
            size_t j = i;
            while (j < in.size() && (in[j] == ' ' || in[j] == '\t')) {
                ++j;
            }
            if (j >= in.size() || in[j] == '\r' || in[j] == '\n') {
                i = j;
                continue;
            }
            out.append(in, i, j - i);
            i = j;
            continue;
        }
        out += c;
        ++i;
    }
    while (!out.empty() && out[out.size() - 1] == '\r') {
        out.erase(out.size() - 1);
    }
    return out;
}

/*
**	Second canonicalisation level: every run of blanks and line separators
**	becomes a single space. Saving a game rewrites the scenario INI, which
**	turns the '\r' separators of a briefing into spaces -- the same mission then
**	arrives as one long paragraph when it is restored from the save file, and
**	would never match the table again. Flattening both sides makes the lookup
**	indifferent to line breaks, which no translator can be expected to match.
*/
std::string FlattenKey(const std::string& in)
{
    std::string out;
    out.reserve(in.size());
    bool pending_space = false;
    for (size_t i = 0; i < in.size(); ++i) {
        const char c = in[i];
        // '@' is the paragraph separator Westwood's INIClass::Get_TextBlock
        // leaves inside briefing text (e.g. the LANDCOM dossiers). Translation
        // tables store those paragraphs separated by blanks/'\r', so treat '@'
        // as whitespace too. Otherwise expansion briefings with '@' can never
        // match their table entry and stay in English.
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t' || c == '@') {
            pending_space = true;
            continue;
        }
        if (pending_space && !out.empty()) {
            out += ' ';
        }
        pending_space = false;
        out += c;
    }
    return out;
}

/*
**	Last-resort key canonicaliser. Westwood scenario INIs write faction names
**	in mixed case ("Nod has launched a missile...") while the translation table
**	was authored with uppercase factions ("NOD has launched a missile...").
**	Neither NormalizeKey nor FlattenKey folds case, so those entries silently
**	fell back to English. This form folds ASCII A-Z to a-z and treats '#' as a
**	paragraph separator too: the scenario parser emits "Infiltration!## Nod
**	has breached...", where '##' stands for the table's '\r'. Runs of blanks,
**	line breaks, '@' and '#' collapse to one space on BOTH sides.
*/
std::string AsciiFoldKey(const std::string& in)
{
    std::string out;
    out.reserve(in.size());
    bool pending_space = false;
    for (size_t i = 0; i < in.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t' || c == '@' || c == '#') {
            pending_space = true;
            continue;
        }
        if (pending_space && !out.empty()) {
            out += ' ';
        }
        pending_space = false;
        if (c >= 'A' && c <= 'Z') {
            out += static_cast<char>(c + ('a' - 'A'));
        } else {
            out += static_cast<char>(c);
        }
    }
    return out;
}

// Vanilla-Conquer specific table: "<numeric TXT_ id>\t中文" for string-table
// entries, or "<English literal>\t中文" for hard coded strings. '#' comments.
size_t LoadTsv(const std::string& path,
               int ns,
               std::unordered_map<std::string, std::string>& by_text)
{
    std::ifstream fi(path.c_str(), std::ios::binary);
    if (!fi) {
        return 0;
    }
    size_t added = 0;
    std::string line;
    while (std::getline(fi, line)) {
        if (!line.empty() && line[line.size() - 1] == '\r') {
            line.erase(line.size() - 1);
        }
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const size_t tab = line.find('\t');
        if (tab == std::string::npos) {
            continue;
        }
        std::string key = UnescapeTsv(line.substr(0, tab));
        std::string val = UnescapeTsv(line.substr(tab + 1));
        if (key.empty() || val.empty()) {
            continue;
        }
        bool numeric = true;
        for (size_t i = 0; i < key.size(); ++i) {
            if (key[i] < '0' || key[i] > '9') {
                numeric = false;
                break;
            }
        }
        if (numeric && ns >= 0 && ns < 2) {
            g_by_id[ns][std::atoi(key.c_str())] = val;
        } else if (!numeric) {
            by_text[key] = val;
            const std::string normalized = NormalizeKey(key);
            if (normalized != key && !normalized.empty()) {
                by_text[normalized] = val;
            }
            const std::string flattened = FlattenKey(key);
            if (flattened != key && !flattened.empty() && flattened != normalized) {
                by_text[flattened] = val;
            }
            // Build the case-folded fallback index. If two keys fold to the
            // same form but carry different translations, disable that fold
            // (empty value) instead of guessing: the exact chain above still
            // handles both original spellings correctly.
            const std::string folded = AsciiFoldKey(key);
            if (!folded.empty()) {
                std::unordered_map<std::string, std::string>::iterator fit =
                    g_by_text_fold.find(folded);
                if (fit == g_by_text_fold.end()) {
                    g_by_text_fold[folded] = val;
                } else if (fit->second != val) {
                    fit->second.clear();
                }
            }
        }
        ++added;
    }
    return added;
}

// Westwood's "dipthong" compression is still present in CONQUER.ENG: bytes
// >= 0x80 encode a frequent letter pair, and 0x1B (KA_EXTEND) escapes a high
// codepage byte. Translation tables are plain UTF-8 English, so normalise
// the original before looking it up. Pure ASCII is returned unchanged.
const char kDipCommon[16] = {' ', 'e', 't', 'a', 'i', 'n', 'o', 's',
                            'r', 'l', 'h', 'c', 'd', 'u', 'p', 'm'};
const char kDipPair[16][8] = {
    {'t', 'a', 's', 'i', 'o', ' ', 'w', 'b'}, {' ', 'r', 'n', 's', 'd', 'a', 'l', 'm'},
    {'h', ' ', 'i', 'e', 'o', 'r', 'a', 's'}, {'n', 'r', 't', 'l', 'c', ' ', 's', 'y'},
    {'n', 's', 't', 'c', 'l', 'o', 'e', 'r'}, {' ', 'd', 't', 'g', 'e', 's', 'i', 'o'},
    {'n', 'r', ' ', 'u', 'f', 'm', 's', 'w'}, {' ', 't', 'e', 'p', '.', 'i', 'c', 'a'},
    {'e', ' ', 'o', 'i', 'a', 'd', 'u', 'r'}, {' ', 'l', 'a', 'e', 'i', 'y', 'o', 'd'},
    {'e', 'i', 'a', ' ', 'o', 't', 'r', 'u'}, {'e', 't', 'o', 'a', 'k', 'h', 'l', 'r'},
    {' ', 'e', 'i', 'u', ',', '.', 'o', 'a'}, {'n', 's', 'r', 'c', 't', 'l', 'a', 'i'},
    {'l', 'e', 'o', 'i', 'r', 'a', 't', 'p'}, {'e', 'a', 'o', 'i', 'p', ' ', 'b', 'm'},
};

std::string Undipthong(const char* s)
{
    std::string out;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(s);
    while (*p) {
        unsigned char c = *p++;
        if (c == 0x1B) { // KA_EXTEND
            if (!*p) {
                break;
            }
            out += static_cast<char>(static_cast<unsigned char>(*p++ + 127));
            continue;
        }
        if (c & 0x80) {
            c &= 0x7F;
            const int common = (c & 0x78) >> 3;
            out += kDipCommon[common];
            c = static_cast<unsigned char>(kDipPair[common][c & 0x07]);
        }
        out += static_cast<char>(c);
    }
    return out;
}

// Loads every bundled .ckf found in `dir`, smallest cell height first.
size_t LoadFonts(const std::string& slash)
{
    g_fonts.clear();
    std::vector<int> used_heights;
    for (size_t i = 0; i < sizeof(kFontFiles) / sizeof(kFontFiles[0]); ++i) {
        const std::string path = slash + kFontFiles[i];
        if (!FileExists(path)) {
            continue;
        }
        CKFFont font;
        if (!font.Load(path)) {
            continue;
        }
        // The legacy names can describe the same size as a generated file;
        // keep the first one so the small set stays predictable.
        bool duplicate = false;
        for (size_t k = 0; k < used_heights.size(); ++k) {
            if (used_heights[k] == font.LineHeight()) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            continue;
        }
        used_heights.push_back(font.LineHeight());
        g_fonts.push_back(font);
    }
    // Insertion order is already ascending for the generated names, but the
    // legacy ones can arrive out of order.
    for (size_t i = 0; i + 1 < g_fonts.size(); ++i) {
        for (size_t k = 0; k + 1 < g_fonts.size() - i; ++k) {
            if (g_fonts[k].LineHeight() > g_fonts[k + 1].LineHeight()) {
                std::swap(g_fonts[k], g_fonts[k + 1]);
            }
        }
    }
    g_font_slot = g_fonts.empty() ? 0 : g_fonts.size() / 2;
    g_legacy_height = 0;
    return g_fonts.size();
}

// Loads all bundled assets from one directory. All translations live in a
// single zh-cn.tsv: numeric TXT_ ids go to by_id, English literals to by_text.
// Hand-edited override entries are at the end of the file, so later lines
// override earlier ones just as vc.tsv used to override ui.tsv.
bool TryInitFrom(const std::string& dir, std::string& used_dir)
{
    const std::string slash = dir.empty() ? std::string() : (dir + "/");
    if (LoadFonts(slash) == 0) {
        return false;
    }

    if (FileExists(slash + "zh-cn.tsv")) {
        LoadTsv(slash + "zh-cn.tsv", NS_TD, g_by_text);
    } else {
        // Older deployments store the same data in split tables. Loading them
        // keeps universal injection working after an exe/compiler swap without
        // requiring a translation-data migration first.
        LoadTsv(slash + "ui.tsv", NS_TD, g_by_text);
        LoadTsv(slash + "td.tsv", NS_TD, g_by_text);
        LoadTsv(slash + "vc.tsv", NS_TD, g_by_text);
    }
    // FMV subtitles are optional and kept independent of the string table:
    // a single standard-SRT file in a dedicated subtitles/ subdirectory.
    // An absent file simply disables subtitles.
    const std::string srtPath = slash + "subtitles/fmv_zh-cn.srt";
    if (FileExists(srtPath)) {
        LoadFmvTable(srtPath);
    }
    used_dir = dir;
    g_active = true;
    if (getenv("VC_I18N_PROBE")) {
        FILE* fp = fopen("vc_i18n.log", "a");
        if (fp) {
            fprintf(fp,
                    "i18n ready dir=[%s] by_id=%d by_text=%d Repair=[%s] Sell=[%s]\n",
                    dir.c_str(),
                    static_cast<int>(g_by_id[0].size() + g_by_id[1].size()),
                    static_cast<int>(g_by_text.size()),
                    TranslateNs(NS_NONE, -1, "Repair"),
                    TranslateNs(NS_NONE, -1, "Sell"));
            fclose(fp);
        }
    }
    return true;
}

} // namespace

void SetGlyphScale(int scale)
{
    g_glyph_scale = (scale >= 1 && scale <= 4) ? scale : 1;
}

int GlyphScale()
{
    return g_glyph_scale;
}

bool Init(const std::string& font_path, const std::string& table_path)
{
    g_active = false;
    g_by_id[0].clear();
    g_by_id[1].clear();
    g_by_text.clear();
    g_by_text_fold.clear();
    if (!font_path.empty()) {
        CKFFont font;
        if (!font.Load(font_path)) {
            return false;
        }
        g_fonts.clear();
        g_fonts.push_back(font);
        g_font_slot = 0;
        g_legacy_height = 0;
    }
    if (g_fonts.empty()) {
        return false;
    }
    if (!table_path.empty()) {
        LoadTsv(table_path, NS_TD, g_by_text);
    }
    g_active = CurFont().Valid();
    return g_active;
}

bool AutoInit()
{
    if (g_active) {
        return true;
    }
    if (g_init_attempts >= 3) {
        return false;
    }
    ++g_init_attempts;

    std::vector<std::string> dirs;
    const char* env = std::getenv("VC_I18N_DIR");
    if (env && *env) {
        dirs.push_back(env);
    }
    dirs.push_back("resources/i18n/zh-cn");
    dirs.push_back("i18n/zh-cn");
    dirs.push_back("../resources/i18n/zh-cn");
    dirs.push_back("../../resources/i18n/zh-cn");
    dirs.push_back(".");

    std::string used;
    for (size_t i = 0; i < dirs.size(); ++i) {
        if (TryInitFrom(dirs[i], used)) {
            return true;
        }
    }
    return false;
}

bool Active()
{
    return g_active && CurFont().Valid();
}

void SetInk(int palette_index)
{
    g_ink = palette_index;
}

int Ink()
{
    return g_ink;
}

void Shutdown()
{
    g_active = false;
    g_init_attempts = 0;
    g_fonts.clear();
    g_font_slot = 0;
    g_legacy_height = 0;
    g_by_id[0].clear();
    g_by_id[1].clear();
    g_by_text.clear();
    g_by_text_fold.clear();
    ClearSubtitles();
    g_fmvTable.clear();
    g_fmvCurrentMovie.clear();
    g_fmvCurrentText.clear();
}

std::string ToU8(const std::u32string& u32)
{
    std::string out;
    for (size_t i = 0; i < u32.size(); ++i) {
        AppendUtf8(out, static_cast<uint32_t>(u32[i]));
    }
    return out;
}

std::u32string ToU32(const char* utf8)
{
    std::u32string out;
    if (!utf8) {
        return out;
    }
    const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8);
    while (*p) {
        uint32_t cp;
        const unsigned char a = p[0];
        if (a < 0x80) {
            cp = a;
            p += 1;
        } else if ((a & 0xE0) == 0xC0 && p[1]) {
            cp = (static_cast<uint32_t>(a & 0x1F) << 6) | (p[1] & 0x3F);
            p += 2;
        } else if ((a & 0xF0) == 0xE0 && p[1] && p[2]) {
            cp = (static_cast<uint32_t>(a & 0x0F) << 12) | (static_cast<uint32_t>(p[1] & 0x3F) << 6)
                 | (p[2] & 0x3F);
            p += 3;
        } else if ((a & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            cp = (static_cast<uint32_t>(a & 0x07) << 18) | (static_cast<uint32_t>(p[1] & 0x3F) << 12)
                 | (static_cast<uint32_t>(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
            p += 4;
        } else {
            cp = a; // invalid lead byte: keep it visible as a single codepoint
            p += 1;
        }
        out.push_back(static_cast<char32_t>(cp));
    }
    return out;
}

uint32_t NextCodepoint(const char*& p)
{
    const unsigned char* s = reinterpret_cast<const unsigned char*>(p);
    const unsigned char a = s[0];
    uint32_t cp;
    if (a < 0x80) {
        cp = a;
        p += 1;
    } else if ((a & 0xE0) == 0xC0 && s[1]) {
        cp = (static_cast<uint32_t>(a & 0x1F) << 6) | (s[1] & 0x3F);
        p += 2;
    } else if ((a & 0xF0) == 0xE0 && s[1] && s[2]) {
        cp = (static_cast<uint32_t>(a & 0x0F) << 12) | (static_cast<uint32_t>(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        p += 3;
    } else if ((a & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        cp = (static_cast<uint32_t>(a & 0x07) << 18) | (static_cast<uint32_t>(s[1] & 0x3F) << 12)
             | (static_cast<uint32_t>(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        p += 4;
    } else {
        cp = a;
        p += 1;
    }
    return cp;
}

unsigned Measure(const char* utf8)
{
    if (!Active() || !utf8) {
        return 0;
    }
    // Hard-coded English UI literals never pass through Text_String(), so
    // resolve them here too. Measuring the translated text keeps centering,
    // clipping and button sizing consistent with what Draw() will render.
    const char* text = IsAscii(utf8) ? TranslateNs(NS_NONE, -1, utf8) : utf8;
    const std::u32string u = ToU32(text);
    unsigned width = 0;
    unsigned largest = 0;
    for (size_t i = 0; i < u.size(); ++i) {
        const char32_t cp = u[i];
        if (cp == '\n' || cp == '\r') {
            largest = std::max(largest, width);
            width = 0;
        } else {
            width += static_cast<unsigned>(CurFont().Advance(static_cast<uint32_t>(cp))) * g_glyph_scale;
        }
    }
    return std::max(largest, width);
}

int Draw(Surface& surface, const char* utf8, int x, int y)
{
    if (!surface.pixels || !Active() || !utf8) {
        return 0;
    }
    const char* text = IsAscii(utf8) ? TranslateNs(NS_NONE, -1, utf8) : utf8;
    const std::u32string u = ToU32(text);
    const int scale = g_glyph_scale;
    const int cell = CurFont().LineHeight();
    const int line_height = (cell > 0 ? cell : 1) * scale;
    // Vertically centre the (shorter) CJK cell inside the legacy cell so the
    // text sits in the middle of buttons and list rows instead of hugging the
    // top border. Scaled banners own their box (SetFacePx) and skip this.
    int top = y;
    // Centre the shorter CJK cell inside the legacy cell -- but only when the
    // face was derived from that legacy height. A call site that pinned the
    // face itself (SetFacePx) has already laid the box out around this exact
    // cell; adding the legacy offset on top pushes the glyph one row past the
    // bottom of a button interior that just fits, and the descenders get cut.
    if (scale == 1 && g_face_px <= 0 && g_legacy_height > cell) {
        top += ((g_legacy_height - cell) / 2);
    }
    const int start_x = x;
    int cx = x;
    int cy = top;
    int right = x;

    // The game asks for a specific palette index; every lit pixel uses it.
    // Using the .FNT gradient row instead made CJK text pick up whatever
    // colours the Latin glyph shading happened to reference. A negative value
    // means the caller did not decide, in which case slot 1 of the installed
    // ramp is the plain foreground colour.
    int color = surface.color;
    if (color < 0) {
        color = surface.palette ? surface.palette[1] : 255;
    }
    const uint8_t index = static_cast<uint8_t>(color);

    for (size_t i = 0; i < u.size(); ++i) {
        const uint32_t cp = static_cast<uint32_t>(u[i]);
        if (cp == '\n' || cp == '\r') {
            // Westwood's Format_Window_String wraps with a bare '\r', and the
            // original 8-bit blitter advances the line for both '\n' and '\r'.
            // Treating '\r' as a plain carriage return stacked every wrapped
            // line on top of the first one, which is what made the mission
            // briefing look like garbage. A "\r\n" pair counts as one break so
            // the dialog height computed by Format_Window_String still matches.
            if (cp == '\r' && (i + 1) < u.size() && u[i + 1] == '\n') {
                ++i;
            }
            cx = start_x;
            cy += line_height;
            continue;
        }

        // Paint one logical pixel as a scale x scale block (nearest neighbour).
        // Bounds are checked per physical pixel so a scaled glyph clipped by
        // the viewport edge never writes out of the surface.
        const auto putBlock = [&](int lx, int ly) {
            for (int sy = 0; sy < scale; ++sy) {
                const int py = ly * scale + sy;
                if (py < 0 || py >= surface.height) continue;
                uint8_t* row = surface.pixels + py * surface.pitch;
                for (int sx = 0; sx < scale; ++sx) {
                    const int px = lx * scale + sx;
                    if (px < 0 || px >= surface.width) continue;
                    row[px] = index;
                }
            }
        };

        const int advance = CurFont().Advance(cp);
        const Glyph* g = CurFont().Find(cp);

        if (!g) {
            // Missing glyph: draw a hollow "tofu" box so gaps are obvious.
            const int box_w = std::max(4, advance - 2);
            const int box_h = std::max(1, cell - 1);
            for (int t = 0; t < box_w; ++t) {
                putBlock(cx + t, cy);
                putBlock(cx + t, cy + box_h - 1);
            }
            for (int t = 0; t < box_h; ++t) {
                putBlock(cx, cy + t);
                putBlock(cx + box_w - 1, cy + t);
            }
            cx += advance * scale;
            right = std::max(right, cx);
            continue;
        }

        for (int gy = 0; gy < g->height; ++gy) {
            for (int gx = 0; gx < g->width; ++gx) {
                uint8_t intensity = 0;
                if (!CurFont().Sample(*g, gx, gy, intensity) || intensity < 96) {
                    continue;
                }
                putBlock(cx + g->xoffset + gx, cy + g->yoffset + gy);
            }
        }
        cx += advance * scale;
        right = std::max(right, cx);
    }
    return right - start_x;
}

const char* TranslateNs(int ns, int string_id, const char* english)
{
    if (!g_active) {
        AutoInit();
    }
    if (!g_active) {
        return english;
    }

    // 1. Per-game string-table id. Only the TD table is loaded; other
    //    namespaces are kept empty for call compatibility.
    if (ns >= 0 && ns < 2 && string_id >= 0) {
        std::unordered_map<int, std::string>::const_iterator it = g_by_id[ns].find(string_id);
        if (it != g_by_id[ns].end()) {
            TraceLookup("BY_ID", english, it->second.c_str());
            return it->second.c_str();
        }
    }

    // 2. English literal (hard-coded UI, INI labels, mod strings).
    if (english && *english) {
        std::unordered_map<std::string, std::string>::const_iterator it = g_by_text.find(english);
        if (it != g_by_text.end()) {
            TraceLookup("EXACT", english, it->second.c_str());
            return it->second.c_str();
        }

        // Line separators in multi-line blocks vary by code path; retry with the
        // canonical form before giving up.
        const std::string normalized = NormalizeKey(english);
        if (normalized != english) {
            it = g_by_text.find(normalized);
            if (it != g_by_text.end()) {
                TraceLookup("NORMALIZE", english, it->second.c_str());
                return it->second.c_str();
            }
        }
        const std::string flattened = FlattenKey(english);
        if (flattened != english) {
            it = g_by_text.find(flattened);
            if (it != g_by_text.end()) {
                TraceLookup("FLATTEN", english, it->second.c_str());
                return it->second.c_str();
            }
        }

        // 3b. ASCII case / paragraph-folded last resort. Only reached when
        // every exact and whitespace-canonical form has missed. Ambiguous
        // folds were disabled while loading, so a hit here is unambiguous.
        const std::string folded = AsciiFoldKey(english);
        if (!folded.empty()) {
            std::unordered_map<std::string, std::string>::const_iterator fit =
                g_by_text_fold.find(folded);
            if (fit != g_by_text_fold.end() && !fit->second.empty()) {
                TraceLookup("FOLD", english, fit->second.c_str());
                return fit->second.c_str();
            }
        }

        bool compressed = false;
        for (const char* p = english; *p; ++p) {
            const unsigned char c = static_cast<unsigned char>(*p);
            if (c >= 0x80 || c == 0x1B) {
                compressed = true;
                break;
            }
        }
        if (compressed) {
            // CONQUER.ENG is dipthong-compressed; the tables hold plain English.
            const std::string plain = Undipthong(english);
            it = g_by_text.find(plain);
            if (it != g_by_text.end()) {
                TraceLookup("UNDIPTHONG", english, it->second.c_str());
                return it->second.c_str();
            }
            const std::string plain_folded = AsciiFoldKey(plain);
            if (!plain_folded.empty()) {
                std::unordered_map<std::string, std::string>::const_iterator fit =
                    g_by_text_fold.find(plain_folded);
                if (fit != g_by_text_fold.end() && !fit->second.empty()) {
                    TraceLookup("UNDIPTHONG_FOLD", english, fit->second.c_str());
                    return fit->second.c_str();
                }
            }
        }
        TraceLookup("MISS", english, nullptr);
    }
    return english;
}

const char* Translate(int string_id, const char* english)
{
    return TranslateNs(NS_TD, string_id, english);
}

const char* RepairTruncatedTail(const char* text, size_t prefix_bytes,
                                std::string& out, size_t& out_prefix_len)
{
    out_prefix_len = 0;
    if (!text) return nullptr;
    const size_t n = std::strlen(text);
    if (n == 0) return nullptr;

    // 1. Locate a trailing INCOMPLETE UTF-8 sequence: walk back over
    //    continuation bytes until a lead byte is found, then check whether
    //    its expected continuation count is present. Anything else means
    //    the string is intact and needs no repair.
    size_t tail = n;
    size_t cont = 0;
    while (tail > 0) {
        const unsigned char c = static_cast<unsigned char>(text[tail - 1]);
        if ((c & 0xC0) == 0x80) { ++cont; --tail; continue; }
        break;
    }
    if (tail == 0) return nullptr;
    const unsigned char lead = static_cast<unsigned char>(text[tail - 1]);
    size_t need = 0;
    if (lead >= 0xC2 && lead <= 0xDF) need = 1;
    else if (lead >= 0xE0 && lead <= 0xEF) need = 2;
    else if (lead >= 0xF0 && lead <= 0xF4) need = 3;
    else return nullptr;                 // ASCII / stray byte: not a truncated tail
    if (need == 0 || cont >= need) return nullptr;
    const size_t cut = tail - 1;         // first byte of the truncated codepoint

    if (prefix_bytes > cut) return nullptr;
    const std::string intact(text + prefix_bytes, cut - prefix_bytes);
    if (intact.empty()) return nullptr;
    const std::string partial(text + cut, n - cut);

    // 2. Search the loaded translation VALUES for a unique value that begins
    //    with the intact body and continues through the partial byte run.
    //    (CheckList rows arrive as "<0x03><space><translation>" -- the two
    //     prefix bytes are preserved verbatim and excluded from matching.)
    std::string found;
    bool have = false;
    auto consider = [&](const std::string& v) -> bool {
        if (v.size() <= intact.size() + partial.size()) return true;
        if (v.compare(0, intact.size(), intact) != 0) return true;
        if (v.compare(intact.size(), partial.size(), partial) != 0) return true;
        if (!have) { found = v; have = true; return true; }
        return found == v;               // duplicate value is fine, differing = ambiguous
    };
    for (std::unordered_map<std::string, std::string>::const_iterator it = g_by_text.begin();
         it != g_by_text.end(); ++it) {
        if (!consider(it->second)) return nullptr;
    }
    for (int ns = 0; ns < 2; ++ns) {
        for (std::unordered_map<int, std::string>::const_iterator it = g_by_id[ns].begin();
             it != g_by_id[ns].end(); ++it) {
            if (!consider(it->second)) return nullptr;
        }
    }
    if (!have) return nullptr;

    out.assign(text, prefix_bytes);
    out += found;
    out_prefix_len = prefix_bytes;
    return out.c_str();
}

void SelectFace(int line_height)
{
    if (g_fonts.empty()) {
        g_font_slot = 0;
        return;
    }
    size_t best = 0;
    for (size_t i = 0; i < g_fonts.size(); ++i) {
        if (g_fonts[i].LineHeight() <= line_height) {
            best = i;
        }
    }
    g_font_slot = best;
}

void SelectFont(int legacy_height)
{
    g_legacy_height = legacy_height;
    // Bitmap CJK glyphs look right at roughly 80% of the cell height the Latin
    // .FNT reports, because that figure covers ascent plus descender space the
    // ideographs do not use. The legacy heights seen in the UI are 16 (the
    // 6pt/8pt hires font) and 12-13 (small labels).
    //
    // For the SMALL in-game faces (tooltips, sidebar rows, build buttons;
    // legacy height <= 14) use the FULL Latin height. Shrinking these by one
    // cell made the ideographs thinner and smaller than the surrounding Latin
    // text, which reads as blurry/muddy at 9-12px. Large menu faces (16) keep
    // the old 80%-style reduction because their extra ascent/descender is real.
    const int target = legacy_height >= 15 ? legacy_height - 3 : legacy_height;
    SelectFace(target);
}

void SetFacePx(int line_height)
{
    g_face_px = line_height;
}

int FacePx()
{
    return g_face_px;
}

int LineHeight()
{
    return Active() ? static_cast<int>(CurFont().LineHeight()) * g_glyph_scale : 0;
}

int CellHeight()
{
    return Active() ? static_cast<int>(CurFont().LineHeight()) * g_glyph_scale : 0;
}

unsigned Advance(char32_t codepoint)
{
    return Active()
        ? static_cast<unsigned>(CurFont().Advance(static_cast<uint32_t>(codepoint))) * g_glyph_scale
        : 0;
}

bool RasterizeGlyph(uint32_t codepoint, int max_height,
                    std::vector<uint8_t>& mask, int& w, int& h, int& adv)
{
    mask.clear(); w = h = adv = 0;
    if (!Active() || g_fonts.empty()) return false;

    // Pick the largest loaded font that fits within max_height pixels.
    const CKFFont* chosen = nullptr;
    for (size_t i = 0; i < g_fonts.size(); ++i) {
        const CKFFont& f = g_fonts[i];
        if (!f.Valid()) continue;
        const int lh = static_cast<int>(f.LineHeight());
        if (lh <= max_height && (!chosen || lh > (int)chosen->LineHeight())) {
            // Only choose fonts that actually contain this codepoint.
            if (f.Find(codepoint)) chosen = &f;
        }
    }
    if (!chosen) {
        // Fall back to the smallest font if none is <= max_height but it has
        // the glyph; callers can still scale placement.
        for (size_t i = 0; i < g_fonts.size(); ++i) {
            if (g_fonts[i].Valid() && g_fonts[i].Find(codepoint)) {
                chosen = &g_fonts[i]; break;
            }
        }
    }
    if (!chosen) return false;

    const Glyph* g = chosen->Find(codepoint);
    if (!g || g->width == 0 || g->height == 0) return false;

    w = g->width; h = g->height; adv = chosen->Advance(codepoint);
    mask.assign((size_t)w * h, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t intensity = 0;
            if (chosen->Sample(*g, x, y, intensity) && intensity > 0) {
                mask[(size_t)y * w + x] = 255;
            }
        }
    }
    return true;
}

// Break a translated string into lines that fit max_width pixels. Western
// words stay intact (break at the last space); CJK breaks between ideographs.
std::string WrapUtf8(const char* utf8, int max_width)
{
    if (!utf8) {
        return std::string();
    }
    if (!Active() || max_width <= 0) {
        return std::string(utf8);
    }
    const char* text = IsAscii(utf8) ? TranslateNs(NS_NONE, -1, utf8) : utf8;
    const std::u32string u = ToU32(text);
    std::u32string out;
    std::u32string line;
    size_t last_space = std::u32string::npos;
    int width = 0;

    for (size_t i = 0; i < u.size(); ++i) {
        const char32_t cp = u[i];
        if (cp == U'\n' || cp == U'\r') {
            out += line;
            out += U'\n';
            line.clear();
            width = 0;
            last_space = std::u32string::npos;
            continue;
        }
        const int cw = static_cast<int>(Advance(cp));
        if (width + cw > max_width && !line.empty()) {
            size_t cut = line.size();
            if (last_space != std::u32string::npos && last_space > 0) {
                cut = last_space;
            }
            out.append(line, 0, cut);
            out += U'\n';

            std::u32string rest = line.substr(cut);
            while (!rest.empty() && rest[0] == U' ') {
                rest.erase(rest.begin());
            }
            line = rest;
            width = 0;
            for (size_t k = 0; k < line.size(); ++k) {
                width += static_cast<int>(Advance(line[k]));
            }
            last_space = std::u32string::npos;
        }
        if (cp == U' ') {
            last_space = line.size();
        }
        line += cp;
        width += cw;
    }
    out += line;
    return ToU8(out);
}

std::u32string TruncateU32(const std::u32string& text, int max_width)
{
    if (!Active() || max_width <= 0) {
        return text;
    }
    std::u32string out;
    int width = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const int cw = static_cast<int>(Advance(text[i]));
        if (width + cw > max_width) {
            break;
        }
        out += text[i];
        width += cw;
    }
    return out;
}

size_t PrevCodepoint(const char* utf8, size_t byte_pos)
{
    if (!utf8 || byte_pos == 0) {
        return 0;
    }
    size_t p = byte_pos - 1;
    while (p > 0 && (static_cast<unsigned char>(utf8[p]) & 0xC0) == 0x80) {
        --p;
    }
    return p;
}

bool LoadSubtitles(const std::string& path)
{
    std::ifstream fi(path.c_str(), std::ios::binary);
    if (!fi) {
        return false;
    }
    g_subtitles.clear();
    g_subtitle_current.clear();
    double start = -1.0;
    double end = -1.0;
    std::string line;
    while (std::getline(fi, line)) {
        if (!line.empty() && line[line.size() - 1] == '\r') {
            line.erase(line.size() - 1);
        }
        if (line.empty() || line[0] == '#') {
            continue;
        }
        if (line[0] == '%') {
            double a = -1.0, b = -1.0;
            if (std::sscanf(line.c_str() + 1, " %lf : %lf", &a, &b) == 2) {
                start = a;
                end = b;
            }
            continue;
        }
        if (line[0] == '>' && start >= 0.0) {
            size_t p = line.find_first_not_of(" \t", 1);
            Subtitle sub;
            sub.start = start;
            sub.end = end;
            sub.text = (p == std::string::npos) ? std::string() : line.substr(p);
            g_subtitles.push_back(sub);
            start = -1.0;
            end = -1.0;
        }
    }
    return !g_subtitles.empty();
}

bool LoadMovieSubtitles(const char* vqa_filename)
{
    ClearSubtitles();
    if (!vqa_filename || !*vqa_filename) {
        return false;
    }
    std::string name(vqa_filename);
    const size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos) {
        name = name.substr(slash + 1);
    }
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos) {
        name = name.substr(0, dot);
    }
    for (size_t i = 0; i < name.size(); ++i) {
        name[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
    }
    if (name.empty()) {
        return false;
    }

    std::vector<std::string> dirs;
    const char* env = std::getenv("VC_I18N_DIR");
    if (env && *env) {
        dirs.push_back(env);
    }
    dirs.push_back("resources/i18n/zh-cn");
    dirs.push_back("i18n/zh-cn");
    dirs.push_back("../resources/i18n/zh-cn");
    dirs.push_back("../../resources/i18n/zh-cn");
    dirs.push_back(".");
    for (size_t i = 0; i < dirs.size(); ++i) {
        const std::string path = dirs[i] + "/subtitles/" + name + ".cksub";
        if (FileExists(path) && LoadSubtitles(path)) {
            return true;
        }
    }
    return false;
}

const char* SubtitleAt(double progress_percent)
{
    g_subtitle_current.clear();
    for (size_t i = 0; i < g_subtitles.size(); ++i) {
        const Subtitle& s = g_subtitles[i];
        if (progress_percent >= s.start && progress_percent <= s.end && !s.text.empty()) {
            g_subtitle_current = s.text;
            break;
        }
    }
    return g_subtitle_current.c_str();
}

void ClearSubtitles()
{
    g_subtitles.clear();
    g_subtitle_current.clear();
}

// Parse "HH:MM:SS,mmm" (also accepts '.' as the millisecond separator) into
// seconds from movie start. Returns -1.0 on malformed input.
static double ParseSrtTime(const std::string& s)
{
    size_t h = s.find(':');
    if (h == std::string::npos) return -1.0;
    size_t m = s.find(':', h + 1);
    if (m == std::string::npos) return -1.0;
    size_t dot = s.find_first_of(",.");
    if (dot == std::string::npos || dot < m) return -1.0;
    int hh = std::atoi(s.substr(0, h).c_str());
    int mm = std::atoi(s.substr(h + 1, m - h - 1).c_str());
    int ss = std::atoi(s.substr(m + 1, dot - m - 1).c_str());
    std::string frac = s.substr(dot + 1);
    int ms = std::atoi(frac.c_str());
    if (frac.size() == 1) ms *= 100;
    else if (frac.size() == 2) ms *= 10;
    return hh * 3600.0 + mm * 60.0 + ss + ms / 1000.0;
}

// Load a single-file SRT subtitle corpus. Movies are separated by
// "NOTE movie=<name>" lines; each cue is a standard SRT block:
//   <index> / HH:MM:SS,mmm --> HH:MM:SS,mmm / text lines.
bool LoadFmvTable(const std::string& path)
{
    std::ifstream fi(path.c_str(), std::ios::binary);
    if (!fi) return false;
    g_fmvTable.clear();
    g_fmvCurrentMovie.clear();
    g_fmvCurrentText.clear();

    std::string movie;
    double start = -1.0;
    double end = -1.0;
    std::vector<std::string> lines;
    std::string line;

    bool haveTiming = false;
    while (std::getline(fi, line)) {
        if (!line.empty() && line[line.size() - 1] == '\r') line.erase(line.size() - 1);
        // A NOTE line switches movie; flush any pending cue first.
        // "NOTE movie=" is 11 chars; comparing only 10 ("NOTE movie") never
        // matches and silently drops every cue. Keep this length in sync.
        if (line.compare(0, 11, "NOTE movie=") == 0) {
            if (haveTiming && !lines.empty() && end > start && !movie.empty()) {
                std::string text;
                for (size_t i = 0; i < lines.size(); ++i) {
                    if (i) text += "\n";
                    text += lines[i];
                }
                FmvCue cue;
                cue.start = start;
                cue.end = end;
                cue.text = text;
                g_fmvTable[movie].push_back(cue);
            }
            lines.clear();
            haveTiming = false;
            movie = NormalizeMovieName(line.c_str() + 11);
            continue;
        }
        if (line.empty()) continue;
        // Timing line: "HH:MM:SS,mmm --> HH:MM:SS,mmm"
        size_t arrow = line.find("-->");
        if (arrow != std::string::npos) {
            // Flush previous cue if text was accumulated without a new timing.
            if (haveTiming && !lines.empty() && end > start && !movie.empty()) {
                std::string text;
                for (size_t i = 0; i < lines.size(); ++i) {
                    if (i) text += "\n";
                    text += lines[i];
                }
                FmvCue cue;
                cue.start = start;
                cue.end = end;
                cue.text = text;
                g_fmvTable[movie].push_back(cue);
            }
            lines.clear();
            std::string a = line.substr(0, arrow);
            std::string b = line.substr(arrow + 3);
            // Trim leading/trailing spaces.
            while (!a.empty() && a[0] == ' ') a.erase(0, 1);
            while (!a.empty() && a[a.size() - 1] == ' ') a.erase(a.size() - 1);
            while (!b.empty() && b[0] == ' ') b.erase(0, 1);
            while (!b.empty() && b[b.size() - 1] == ' ') b.erase(b.size() - 1);
            start = ParseSrtTime(a);
            end = ParseSrtTime(b);
            haveTiming = (start >= 0.0 && end > start);
            continue;
        }
        // Pure numeric SRT cue index - ignore.
        bool numeric = !line.empty();
        for (size_t i = 0; i < line.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(line[i]))) { numeric = false; break; }
        }
        if (numeric) continue;
        // Text line belonging to the current cue.
        if (haveTiming) lines.push_back(line);
    }
    // Final cue.
    if (haveTiming && !lines.empty() && end > start && !movie.empty()) {
        std::string text;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (i) text += "\n";
            text += lines[i];
        }
        FmvCue cue;
        cue.start = start;
        cue.end = end;
        cue.text = text;
        g_fmvTable[movie].push_back(cue);
    }
    return !g_fmvTable.empty();
}

bool LoadFmvMovie(const char* vqa_filename)
{
    g_fmvCurrentMovie = NormalizeMovieName(vqa_filename);
    g_fmvCurrentText.clear();
    if (g_fmvCurrentMovie.empty()) return false;
    return g_fmvTable.find(g_fmvCurrentMovie) != g_fmvTable.end();
}

const char* FmvSubtitleAt(int frame)
{
    g_fmvCurrentText.clear();
    if (g_fmvCurrentMovie.empty()) return "";
    std::unordered_map<std::string, std::vector<FmvCue> >::const_iterator it =
        g_fmvTable.find(g_fmvCurrentMovie);
    if (it == g_fmvTable.end()) return "";
    // VQA callback supplies a frame index; convert to real seconds so the
    // SRT timestamps (voice-aligned) decide when a subtitle is visible.
    // Add half a frame: the legacy table stored round(seconds*fps), so the
    // frame centre is offset by up to 0.5 frame from the SRT start. Without
    // this, the first frame of a cue could fall just before s.start and be
    // skipped (error measured <= 0.0333s across all 874 cues).
    const double t = (static_cast<double>(frame) + 0.5) / FMV_SUBTITLE_FPS;
    for (size_t i = 0; i < it->second.size(); ++i) {
        const FmvCue& s = it->second[i];
        if (t >= s.start && t < s.end) {
            g_fmvCurrentText = s.text;
            break;
        }
    }
    return g_fmvCurrentText.c_str();
}

void ClearFmvMovie()
{
    g_fmvCurrentMovie.clear();
    g_fmvCurrentText.clear();
}

const char* FmvCurrentMovie()
{
    return g_fmvCurrentMovie.c_str();
}

size_t FmvMovieCount()
{
    return g_fmvTable.size();
}

size_t FmvEntryCount(const char* vqa_filename)
{
    const std::string name = NormalizeMovieName(vqa_filename);
    if (name.empty()) return 0;
    std::unordered_map<std::string, std::vector<FmvCue> >::const_iterator it =
        g_fmvTable.find(name);
    return it == g_fmvTable.end() ? 0 : it->second.size();
}

void FmvMovieRange(const char* vqa_filename, int& first_frame, int& last_frame)
{
    first_frame = last_frame = -1;
    const std::string name = NormalizeMovieName(vqa_filename);
    if (name.empty()) return;
    std::unordered_map<std::string, std::vector<FmvCue> >::const_iterator it =
        g_fmvTable.find(name);
    if (it == g_fmvTable.end() || it->second.empty()) return;
    // Diagnostics are reported in frames to match the VQ callback clock.
    first_frame = static_cast<int>(it->second.front().start * FMV_SUBTITLE_FPS + 0.5);
    last_frame = static_cast<int>(it->second.back().end * FMV_SUBTITLE_FPS + 0.5);
}

size_t TableSize()
{
    return g_by_text.size() + g_by_id[0].size() + g_by_id[1].size();
}

size_t GlyphCount()
{
    return Active() ? CurFont().GlyphCount() : 0;
}

size_t MissingGlyphs(const char* utf8)
{
    if (!Active() || !utf8) {
        return 0;
    }
    const std::u32string u = ToU32(utf8);
    size_t missing = 0;
    for (size_t i = 0; i < u.size(); ++i) {
        const uint32_t cp = static_cast<uint32_t>(u[i]);
        if (cp < 0x20 || cp == 0x20) {
            continue;
        }
        if (!CurFont().Find(cp)) {
            ++missing;
        }
    }
    return missing;
}

} // namespace vc_i18n

const char* VC_I18N_Translate(int string_id, const char* english)
{
    return vc_i18n::Translate(string_id, english);
}

const char* VC_I18N_Translate_Ns(int ns, int string_id, const char* english)
{
    return vc_i18n::TranslateNs(ns, string_id, english);
}
