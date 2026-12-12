// TD 中文启动器 — 原生 Win32，无外部依赖
// 内嵌图形界面 + 注入器逻辑 + 汉化 DLL（RCDATA）。
// 译文表 i18n/zh-cn 放在所选游戏目录；不含游戏原始 exe。
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdint.h>
#include <vector>
#include "universal.h"
#include "fontgen.h"

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "ole32.lib")

static const int WIN_W = 540;
static const int WIN_H = 554;

static const int ID_TITLE  = 1001;
static const int ID_SUB    = 1002;
static const int ID_STATUS = 1003;
static const int ID_LABEL_DIR = 1004;
static const int ID_EDIT_DIR  = 1005;
static const int ID_BROWSE    = 1006;
static const int ID_INFO1  = 1007;
static const int ID_INFO2  = 1008;
static const int ID_LABEL_LANG = 1009;
static const int ID_COMBO_LANG = 1010;
static const int ID_LABEL_GAME = 1011;
static const int ID_COMBO_GAME = 1012;
static const int ID_LABEL_FONT = 1013;
static const int ID_COMBO_FONT = 1014;
static const int ID_GEN_FONT   = 1015;
static const int ID_FONT_HINT  = 1016;
static const int ID_GROUP_GAME = 1017;
static const int ID_GROUP_FONT = 1018;
static const int ID_GROUP_OPT  = 1019;
static const int ID_CHK_AUTOFONT = 1020;
static const int ID_CHK_TRACE = 1021;
static const int ID_CHK_OUTLINE = 1022;
static const int ID_OPT_HINT = 1023;
static const int ID_BIG    = 2001;
static const int ID_EN     = 2002;
static const int ID_HELP   = 2003;
static const int ID_OPEN   = 2004;
static const int ID_FOOT   = 9999;

static HFONT g_fontTitle = nullptr;
static HFONT g_fontSub   = nullptr;
static HFONT g_fontBody  = nullptr;
static HFONT g_fontBtn   = nullptr;
static HFONT g_fontSmall = nullptr;
static HBRUSH g_bannerBrush = nullptr;
static bool g_ready = false;

// 配置：游戏目录 + 界面语言，保存在启动器同目录的 td_launcher.ini
static wchar_t g_gameDir[MAX_PATH] = { 0 };
static wchar_t g_iniPath[MAX_PATH] = { 0 };
static int  g_lang = 0;              // 0 = 简体中文, 1 = English (界面语言)
static bool g_noLangEvent = false;
static wchar_t g_gameLang[64] = { 0 }; // 游戏内语言包目录名，如 zh-cn
static std::vector<wchar_t*> g_langPacks; // i18n/ 下可用的语言包目录名
static bool g_trace = false;         // Trace=1 时开启 FMV 全量诊断追踪（调试用）
static int  g_fmvOutline = 0;        // FmvOutline=1 恢复字幕黑边，默认 0 无黑边
static wchar_t g_fontGenMode[32] = { 0 }; // FontGen=auto/force/off；保留原值，避免界面回写覆盖手工 force
static wchar_t g_fontChoice[512] = { 0 }; // 字库字体下拉框当前文本

// 字库字体预设，顺序与 fontgen 默认优先级一致：simsun → simhei → msyh → arial。
struct FontPreset { const wchar_t* label; const wchar_t* path; };
static const FontPreset kFontPresets[] = {
    { L"SimSun (宋体)", L"C:\\Windows\\Fonts\\simsun.ttc" },
    { L"SimHei (黑体)", L"C:\\Windows\\Fonts\\simhei.ttf" },
    { L"Microsoft YaHei (微软雅黑)", L"C:\\Windows\\Fonts\\msyh.ttc" },
    { L"Arial", L"C:\\Windows\\Fonts\\arial.ttf" },
};

// ---- 双语文本表 --------------------------------------------------------
struct UiText {
    const wchar_t* winTitle;
    const wchar_t* title;
    const wchar_t* sub;
    const wchar_t* ready;
    const wchar_t* notReady;
    const wchar_t* labelDir;
    const wchar_t* browse;
    const wchar_t* browseTitle;
    const wchar_t* infoI18n;
    const wchar_t* infoAdapt;
    const wchar_t* labelLang;
    const wchar_t* labelGameLang;
    const wchar_t* noLangPack;
    const wchar_t* langZh;
    const wchar_t* langEn;
    const wchar_t* big;
    const wchar_t* en;
    const wchar_t* help;
    const wchar_t* openDir;
    const wchar_t* foot;
    const wchar_t* errIncomplete;
    const wchar_t* errTitle;
    const wchar_t* errLaunchTitle;
    const wchar_t* errNotFoundFmt;
    const wchar_t* errNotX64;
    const wchar_t* errExtract;
    const wchar_t* errCreateFmt;
    const wchar_t* errAllocFmt;
    const wchar_t* errWriteFmt;
    const wchar_t* errThreadFmt;
    const wchar_t* errLoad;
    const wchar_t* msgLaunched;
    const wchar_t* labelFont;
    const wchar_t* btnGenFont;
    const wchar_t* fontAuto;
    const wchar_t* fontHint;
    const wchar_t* fontTitle;
    const wchar_t* errFontMissing;
    const wchar_t* msgFontDoneFmt;
    const wchar_t* groupGame;
    const wchar_t* groupFont;
    const wchar_t* groupOptions;
    const wchar_t* chkAutoFont;
    const wchar_t* chkTrace;
    const wchar_t* chkOutline;
    const wchar_t* optionsHint;
};

static const UiText kZh = {
    L"泰伯利亚黎明 中文启动器",
    L"  泰伯利亚黎明  ·  简体中文版",
    L"  运行时注入汉化 · 可自定义游戏目录 · 仅支持 TD",
    L"组件已就绪（译文表独立）",
    L"组件不完整：请检查游戏目录",
    L"游戏目录：",
    L"浏览...",
    L"选择泰伯利亚黎明（C&C95）游戏目录",
    L"译文表：i18n\\<语言包>（独立，可随时更新）",
    L"通用适配：任意编译器/版本主程序自动识别",
    L"界面语言：",
    L"游戏语言：",
    L"（未找到语言包）",
    L"简体中文",
    L"English",
    L"开始游戏  ·  简体中文",
    L"英文原版",
    L"使用说明",
    L"打开目录",
    L"启动后本窗口自动隐藏，游戏退出后清理临时文件并关闭 · 仅支持 Gold CD 游戏数据",
    L"组件不完整。\n请确认所选目录中有 vanillatd.exe、SDL2.dll、OpenAL32.dll 和 i18n\\zh-cn 语言包。",
    L"无法启动",
    L"启动失败",
    L"找不到游戏：%s",
    L"游戏 exe 不是 64 位版本，无法注入。",
    L"无法从程序内释放汉化 DLL。",
    L"启动游戏失败：%lu",
    L"注入失败：VirtualAllocEx %lu",
    L"注入失败：WriteProcessMemory %lu",
    L"注入失败：CreateRemoteThread %lu",
    L"游戏进程无法加载内嵌的汉化 DLL。",
    L"游戏已启动（已注入汉化）",
    L"字库字体：",
    L"生成字库",
    L"自动（宋体→黑体→雅黑→Arial）",
    L"可下拉选择，也可直接输入 .ttf / .ttc 路径",
    L"字体生成",
    L"找不到该 TTF 文件。\n请从下拉框选择，或输入完整的 .ttf / .ttc 路径。",
    L"字库已按原样恢复：%d 个字体，%d 个码点。\n笔画与大小沿用基准字库，仅补入译文新增的字；原字库已备份。",
    L"游戏与语言",
    L"字库",
    L"运行选项",
    L"启动时自动补全字库（仅补缺字）",
    L"FMV 诊断追踪（调试用，会写日志）",
    L"FMV 字幕黑边",
    L"追踪仅用于排查问题，日常游玩建议关闭"
};

static const UiText kEn = {
    L"Tiberian Dawn Chinese Launcher",
    L"  Tiberian Dawn  ·  Chinese Edition",
    L"  Runtime-injection patch · Custom game folder · TD only",
    L"Ready (translation tables are external)",
    L"Incomplete: check the game folder",
    L"Game folder:",
    L"Browse...",
    L"Select the Tiberian Dawn (C&C95) game folder",
    L"Translations: i18n\\<pack> (external, updatable)",
    L"Auto-adapt: detects any compiler / build",
    L"UI language:",
    L"Game language:",
    L"(no language pack found)",
    L"\x7b80\x4f53\x4e2d\x6587",   // 简体中文
    L"English",
    L"Start Game  ·  Chinese",
    L"English Original",
    L"Read Me",
    L"Open Folder",
    L"Window hides on launch; temp files cleaned on exit · Gold CD data only",
    L"Components missing.\nMake sure vanillatd.exe, SDL2.dll, OpenAL32.dll and i18n\\zh-cn exist in the game folder.",
    L"Cannot Start",
    L"Launch Failed",
    L"Game not found: %s",
    L"The game exe is not 64-bit; injection unavailable.",
    L"Failed to extract the language DLL.",
    L"Failed to start game: %lu",
    L"Injection failed: VirtualAllocEx %lu",
    L"Injection failed: WriteProcessMemory %lu",
    L"Injection failed: CreateRemoteThread %lu",
    L"The game process could not load the language DLL.",
    L"Game started (Chinese patch injected)",
    L"Font TTF:",
    L"Rebuild Fonts",
    L"Auto (SimSun -> SimHei -> YaHei -> Arial)",
    L"Pick a preset, or type a .ttf / .ttc path",
    L"Font Generation",
    L"TTF file not found.\nPick one from the list, or type a full .ttf / .ttc path.",
    L"Fonts restored from reference: %d files, %d code points.\nStroke and size kept from the reference fonts; only new characters were added.",
    L"Game & Language",
    L"Font",
    L"Options",
    L"Auto font completion at startup (missing glyphs only)",
    L"FMV diagnostic trace (debug log)",
    L"FMV subtitle outline",
    L"Trace is for troubleshooting; leave off for normal play"
};

static const UiText& T() { return g_lang == 0 ? kZh : kEn; }

// 字体自动补全失败时只提示，不阻断游戏启动（详情写入 fontgen.log）。
static const wchar_t* FontWarnText()
{
    return g_lang == 0
        ? L"字体自动补全失败，部分文字可能显示为方块。\n详情见 i18n\\<语言包>\\fontgen.log。"
        : L"Font auto-generation failed; some characters may show as boxes.\nSee i18n\\<pack>\\fontgen.log.";
}

static HFONT MakeFont(int pt, int weight, const wchar_t* face) {
    HDC dc = GetDC(nullptr);
    int px = -MulDiv(pt, GetDeviceCaps(dc, LOGPIXELSY), 72);
    ReleaseDC(nullptr, dc);
    LOGFONTW lf = {};
    lf.lfHeight = px;
    lf.lfWeight = weight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = DEFAULT_QUALITY;
    lf.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;
    wcscpy_s(lf.lfFaceName, LF_FACESIZE, face);
    HFONT f = CreateFontIndirectW(&lf);
    if (!f) f = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    return f;
}

// 启动器自身所在目录（用于读 ini / 说明文件），与游戏目录分离
static void LauncherDir(wchar_t* out) {
    GetModuleFileNameW(nullptr, out, MAX_PATH);
    wchar_t* slash = wcsrchr(out, L'\\');
    if (slash) *(slash + 1) = 0;
}

// 去掉路径末尾的反斜杠（根目录保留）
static void TrimTrailingSlash(wchar_t* p) {
    size_t n = wcslen(p);
    while (n > 3 && p[n - 1] == L'\\') { p[n - 1] = 0; --n; }
}

static void LoadConfig() {
    LauncherDir(g_iniPath);
    wcscat_s(g_iniPath, MAX_PATH, L"td_launcher.ini");
    GetPrivateProfileStringW(L"Launcher", L"GameDir", L"",
                             g_gameDir, MAX_PATH, g_iniPath);
    TrimTrailingSlash(g_gameDir);
    if (!g_gameDir[0]) {
        // 首次运行：默认启动器所在目录（兼容直接放在游戏目录的用法）
        LauncherDir(g_gameDir);
        TrimTrailingSlash(g_gameDir);
    }
    g_lang = GetPrivateProfileIntW(L"Launcher", L"Language", 0, g_iniPath);
    if (g_lang < 0 || g_lang > 1) g_lang = 0;

    GetPrivateProfileStringW(L"Launcher", L"GameLang", L"zh-cn",
                             g_gameLang, 64, g_iniPath);
    g_trace = GetPrivateProfileIntW(L"Launcher", L"Trace", 0, g_iniPath) != 0;
    g_fmvOutline = GetPrivateProfileIntW(L"Launcher", L"FmvOutline", 0, g_iniPath) ? 1 : 0;
    GetPrivateProfileStringW(L"Launcher", L"FontGen", L"auto",
                             g_fontGenMode, 32, g_iniPath);

    GetPrivateProfileStringW(L"Launcher", L"FontUiChoice", L"",
                             g_fontChoice, 512, g_iniPath);
    if (!g_fontChoice[0]) {
        // 旧配置没有界面选择项：从 FontTtf 反推，没有则默认宋体。
        wchar_t iniTtf[512] = { 0 };
        GetPrivateProfileStringW(L"Launcher", L"FontTtf", L"",
                                 iniTtf, 512, g_iniPath);
        if (!iniTtf[0]) {
            wcscpy_s(g_fontChoice, 512, kFontPresets[0].label);
        } else {
            bool matched = false;
            for (const FontPreset& p : kFontPresets) {
                if (!_wcsicmp(p.path, iniTtf)) {
                    wcscpy_s(g_fontChoice, 512, p.label);
                    matched = true;
                    break;
                }
            }
            if (!matched) wcscpy_s(g_fontChoice, 512, iniTtf);
        }
    }
}

static void SaveConfig() {
    WritePrivateProfileStringW(L"Launcher", L"GameDir", g_gameDir, g_iniPath);
    WritePrivateProfileStringW(L"Launcher", L"Language",
                               g_lang ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"Launcher", L"GameLang", g_gameLang, g_iniPath);
    WritePrivateProfileStringW(L"Launcher", L"Trace", g_trace ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"Launcher", L"FmvOutline", g_fmvOutline ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"Launcher", L"FontGen", g_fontGenMode, g_iniPath);
    WritePrivateProfileStringW(L"Launcher", L"FontUiChoice", g_fontChoice, g_iniPath);
}

// 把下拉框文本解析成字体文件路径列表（写入 ini 的 FontTtf）。
// 返回 false 时 out 保留原始输入，便于提示用户。空 out 表示"自动"模式。
static bool ResolveFontChoice(const wchar_t* text, wchar_t* out, DWORD n)
{
    out[0] = 0;
    if (!text || !*text) return true; // 空 = 自动
    if (!_wcsicmp(text, kZh.fontAuto) || !_wcsicmp(text, kEn.fontAuto)) return true;

    for (const FontPreset& p : kFontPresets) {
        if (!_wcsicmp(text, p.label)) {
            wcscpy_s(out, n, p.path);
            return true;
        }
    }
    // 用户直接输入路径
    if (wcschr(text, L'\\') || wcschr(text, L'/')) {
        wcscpy_s(out, n, text);
        return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
    }
    // 用户输入文件名（simsun / simsun.ttc 等）
    wchar_t cand[MAX_PATH];
    const wchar_t* suffixes[] = { L"", L".ttf", L".ttc", nullptr };
    for (int i = 0; suffixes[i]; ++i) {
        swprintf_s(cand, MAX_PATH, L"C:\\Windows\\Fonts\\%s%s", text, suffixes[i]);
        if (GetFileAttributesW(cand) != INVALID_FILE_ATTRIBUTES) {
            wcscpy_s(out, n, cand);
            return true;
        }
    }
    wcscpy_s(out, n, text);
    return false;
}

// 读取字体下拉框当前文本：优先取选中项（CBS_DROPDOWN 的编辑文本在
// 某些主题/会话下可能为空），用户手输自定义路径时才回退到编辑框文本。
static void ReadFontChoice(HWND combo, wchar_t* out, DWORD n)
{
    out[0] = 0;
    int sel = (int)SendMessageW(combo, CB_GETCURSEL, 0, 0);
    if (sel >= 0)
        SendMessageW(combo, CB_GETLBTEXT, sel, (LPARAM)out);
    if (!out[0]) GetWindowTextW(combo, out, n);
}

// 扫描 <gameDir>\i18n\* 下含 fnt*.ckf 的子目录，作为可选的游戏语言包。
// 语言包只需带字体与译文表即可被发现；不依赖任何硬编码语言列表。
static void ScanLangPacks() {
    for (auto* p : g_langPacks) delete[] p;
    g_langPacks.clear();

    wchar_t pattern[MAX_PATH];
    swprintf_s(pattern, MAX_PATH, L"%s\\i18n\\*", g_gameDir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        wchar_t fontTest[MAX_PATH];
        swprintf_s(fontTest, MAX_PATH, L"%s\\i18n\\%s\\fnt10.ckf", g_gameDir, fd.cFileName);
        if (GetFileAttributesW(fontTest) == INVALID_FILE_ATTRIBUTES) continue;
        size_t n = wcslen(fd.cFileName) + 1;
        wchar_t* name = new wchar_t[n];
        wcscpy_s(name, n, fd.cFileName);
        g_langPacks.push_back(name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    // 上次选择的语言包不在了：回退到 zh-cn 或第一个可用包
    bool found = false;
    for (auto* p : g_langPacks) {
        if (!_wcsicmp(p, g_gameLang)) { found = true; break; }
    }
    if (!found) {
        wcscpy_s(g_gameLang, 64, g_langPacks.empty() ? L"zh-cn" : g_langPacks[0]);
    }
}

// 把目录名显示成友好名称；未知语言直接显示目录名。
static const wchar_t* LangDisplayName(const wchar_t* dir) {
    if (!_wcsicmp(dir, L"zh-cn")) return g_lang == 0 ? L"简体中文" : L"Chinese (Simplified)";
    if (!_wcsicmp(dir, L"zh-tw")) return g_lang == 0 ? L"繁體中文" : L"Chinese (Traditional)";
    if (!_wcsicmp(dir, L"zh-hk")) return g_lang == 0 ? L"繁體中文(香港)" : L"Chinese (HK)";
    if (!_wcsicmp(dir, L"en"))    return L"English";
    if (!_wcsicmp(dir, L"ja"))    return g_lang == 0 ? L"日语" : L"Japanese";
    if (!_wcsicmp(dir, L"ko"))    return g_lang == 0 ? L"韩语" : L"Korean";
    if (!_wcsicmp(dir, L"fr"))    return g_lang == 0 ? L"法语" : L"French";
    if (!_wcsicmp(dir, L"de"))    return g_lang == 0 ? L"德语" : L"German";
    if (!_wcsicmp(dir, L"es"))    return g_lang == 0 ? L"西班牙语" : L"Spanish";
    if (!_wcsicmp(dir, L"ru"))    return g_lang == 0 ? L"俄语" : L"Russian";
    return dir;
}

static bool FileInGame(const wchar_t* rel) {
    wchar_t path[MAX_PATH];
    swprintf_s(path, MAX_PATH, L"%s\\%s", g_gameDir, rel);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static void CheckReady() {
    // dll 已内嵌；译文表按当前选择的语言包校验
    wchar_t rel[MAX_PATH];
    swprintf_s(rel, MAX_PATH, L"i18n\\%s\\zh-cn.tsv", g_gameLang);
    bool ok = FileInGame(L"vanillatd.exe") && FileInGame(rel)
           && FileInGame(L"SDL2.dll") && FileInGame(L"OpenAL32.dll");
    if (ok) {
        swprintf_s(rel, MAX_PATH, L"i18n\\%s\\fnt10.ckf", g_gameLang);
        ok = FileInGame(rel);
    }
    g_ready = ok;
}

// ---- 内嵌注入器 --------------------------------------------------------

static bool IsX64Exe(const wchar_t* path) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    unsigned char head[0x200] = {};
    DWORD n = 0;
    ReadFile(f, head, sizeof(head), &n, nullptr);
    CloseHandle(f);
    if (n < 0x40 || head[0] != 'M' || head[1] != 'Z') return false;
    uint32_t pe = 0; memcpy(&pe, head + 0x3c, 4);
    if (pe + 24 > n) return false;
    if (memcmp(head + pe, "PE\0\0", 4) != 0) return false;
    uint16_t machine = 0; memcpy(&machine, head + pe + 4, 2);
    return machine == IMAGE_FILE_MACHINE_AMD64;
}

// 把 RCDATA 里的 DLL 写到目标路径
static bool ExtractDll(const wchar_t* outPath) {
    HMODULE hMod = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(hMod, MAKEINTRESOURCEW(101), RT_RCDATA);
    if (!res) return false;
    HGLOBAL gbl = LoadResource(hMod, res);
    if (!gbl) return false;
    void* data = LockResource(gbl);
    DWORD size = SizeofResource(hMod, res);
    if (!data || !size) return false;

    HANDLE f = CreateFileW(outPath, GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(f, data, size, &written, nullptr);
    CloseHandle(f);
    return ok && written == size;
}

struct InjectResult {
    bool ok;
    wchar_t msg[512];
};

// 游戏退出后删除临时释放的 DLL，让目录回到干净状态。
struct CleanupCtx {
    HANDLE hProcess;
    wchar_t dllPath[MAX_PATH];
};
static DWORD WINAPI CleanupThread(LPVOID p) {
    CleanupCtx* c = reinterpret_cast<CleanupCtx*>(p);
    WaitForSingleObject(c->hProcess, INFINITE);
    CloseHandle(c->hProcess);
    for (int i = 0; i < 40; ++i) {
        if (DeleteFileW(c->dllPath)) break;
        Sleep(250);
    }
    delete c;
    // 清理完成，退出启动器进程（窗口已隐藏，无需再保留）
    ExitProcess(0);
    return 0;
}

// 在所选游戏目录释放 DLL，CreateProcess(SUSPENDED) + LoadLibraryW 远程线程注入。
// DLL 与 i18n/<语言包> 同目录树，通过 VC_I18N_DIR 指向所选语言包。
static InjectResult LaunchInjected(HWND hwnd) {
    InjectResult r = {};
    r.ok = false;

    wchar_t gameExe[MAX_PATH], dllPath[MAX_PATH];
    swprintf_s(gameExe, MAX_PATH, L"%s\\vanillatd.exe", g_gameDir);
    // 释放到游戏目录；DLL 会把自己所在目录作为译文表根目录。
    swprintf_s(dllPath, MAX_PATH, L"%s\\vc_i18n_inject.dll", g_gameDir);

    if (GetFileAttributesW(gameExe) == INVALID_FILE_ATTRIBUTES) {
        swprintf_s(r.msg, 512, T().errNotFoundFmt, gameExe);
        return r;
    }
    if (!IsX64Exe(gameExe)) {
        wcscpy_s(r.msg, 512, T().errNotX64);
        return r;
    }
    if (!ExtractDll(dllPath)) {
        wcscpy_s(r.msg, 512, T().errExtract);
        return r;
    }

    // 通用适配：扫描当前 exe 生成 profile 文件，放到 DLL 同目录。
    // 对任意编译器/版本编译的 vanillatd.exe 都能自动定位 hook 点。
    // 扫描失败也不阻断启动 —— 内置 profile / 签名扫描仍会接管。
    {
        UniversalProfile up = {};
        if (AdaptExe(gameExe, up)) {
            WriteProfileFile(g_gameDir, up);
        }
    }

    // 自动扫描译文文件并补齐字库缺字（只写语言包目录，不改游戏 exe）。
    // 扫描结果用签名缓存，第二次启动几乎零开销；失败仅提示，不阻断启动。
    wchar_t langDirW[MAX_PATH];
    swprintf_s(langDirW, MAX_PATH, L"%s\\i18n\\%s", g_gameDir, g_gameLang);
    {
        FontGenResult fr = FontGen_Ensure(langDirW, g_iniPath, false);
        if (fr.ran && !fr.ok) {
            MessageBoxW(hwnd, FontWarnText(),
                        g_lang == 0 ? L"字体提示" : L"Font notice",
                        MB_ICONWARNING | MB_OK);
        }
    }

    // 让子进程加载所选语言包：设置到启动器进程环境，子进程继承。
    // DLL 用 GetEnvironmentVariableA 读取，因此同时写 ANSI 版本（CP_ACP）。
    char langDirA[MAX_PATH * 2];
    WideCharToMultiByte(CP_ACP, 0, langDirW, -1, langDirA, sizeof(langDirA), nullptr, nullptr);
    SetEnvironmentVariableA("VC_I18N_DIR", langDirA);
    // 调试模式：Trace=1 同时打开 FMV 全量追踪与翻译查找链路日志
    // （vc_fmv_trace.jsonl + vc_translate_trace.log），一次勾选即可抓全。
    if (g_trace) {
        SetEnvironmentVariableA("VC_I18N_TRACE", "1");
        SetEnvironmentVariableA("VC_I18N_LOG", "DEBUG");
    } else {
        SetEnvironmentVariableA("VC_I18N_TRACE", nullptr);
        SetEnvironmentVariableA("VC_I18N_LOG", nullptr);
    }
    SetEnvironmentVariableA("VC_I18N_FMV_OUTLINE", g_fmvOutline ? "1" : "0");

    STARTUPINFOW si = {}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, gameExe, nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED, nullptr, g_gameDir, &si, &pi)) {
        swprintf_s(r.msg, 512, T().errCreateFmt, GetLastError());
        return r;
    }

    size_t pathBytes = (wcslen(dllPath) + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(pi.hProcess, nullptr, pathBytes,
                                  MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        TerminateProcess(pi.hProcess, 1);
        swprintf_s(r.msg, 512, T().errAllocFmt, GetLastError());
        return r;
    }
    if (!WriteProcessMemory(pi.hProcess, remote, dllPath, pathBytes, nullptr)) {
        TerminateProcess(pi.hProcess, 1);
        swprintf_s(r.msg, 512, T().errWriteFmt, GetLastError());
        return r;
    }

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto loadLib = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(k32, "LoadLibraryW"));
    HANDLE th = CreateRemoteThread(pi.hProcess, nullptr, 0, loadLib, remote, 0, nullptr);
    if (!th) {
        TerminateProcess(pi.hProcess, 1);
        swprintf_s(r.msg, 512, T().errThreadFmt, GetLastError());
        return r;
    }
    WaitForSingleObject(th, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeThread(th, &exitCode);
    CloseHandle(th);

    if (exitCode == 0) {
        TerminateProcess(pi.hProcess, 1);
        wcscpy_s(r.msg, 512, T().errLoad);
        return r;
    }

    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    // 后台等待游戏退出后清理临时 DLL（进程句柄交给线程关闭）
    CleanupCtx* c = new CleanupCtx();
    c->hProcess = pi.hProcess;
    wcscpy_s(c->dllPath, MAX_PATH, dllPath);
    HANDLE cleanup = CreateThread(nullptr, 0, CleanupThread, c, 0, nullptr);
    if (cleanup) CloseHandle(cleanup); else { CloseHandle(pi.hProcess); delete c; }

    // 隐藏启动器窗口：游戏接管屏幕，同时避免用户误关窗口中断清理线程
    if (hwnd) ShowWindow(hwnd, SW_HIDE);

    r.ok = true;
    wcscpy_s(r.msg, 512, T().msgLaunched);
    return r;
}

static void StartEnglish() {
    wchar_t gameExe[MAX_PATH];
    swprintf_s(gameExe, MAX_PATH, L"%s\\vanillatd.exe", g_gameDir);
    STARTUPINFOW si = {}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    CreateProcessW(nullptr, gameExe, nullptr, nullptr, FALSE,
                   0, nullptr, g_gameDir, &si, &pi);
    if (pi.hThread) CloseHandle(pi.hThread);
    if (pi.hProcess) CloseHandle(pi.hProcess);
}

static HWND Child(HWND parent, int id) { return GetDlgItem(parent, id); }

static void RefreshUI(HWND hwnd) {
    const UiText& t = T();
    SetWindowTextW(hwnd, t.winTitle);
    SetWindowTextW(Child(hwnd, ID_TITLE), t.title);
    SetWindowTextW(Child(hwnd, ID_SUB), t.sub);
    SetWindowTextW(Child(hwnd, ID_STATUS), g_ready ? t.ready : t.notReady);
    SetWindowTextW(Child(hwnd, ID_LABEL_DIR), t.labelDir);
    SetWindowTextW(Child(hwnd, ID_EDIT_DIR), g_gameDir);
    SetWindowTextW(Child(hwnd, ID_BROWSE), t.browse);
    SetWindowTextW(Child(hwnd, ID_INFO1), t.infoI18n);
    SetWindowTextW(Child(hwnd, ID_INFO2), t.infoAdapt);
    SetWindowTextW(Child(hwnd, ID_LABEL_LANG), t.labelLang);
    SetWindowTextW(Child(hwnd, ID_LABEL_GAME), t.labelGameLang);
    SetWindowTextW(Child(hwnd, ID_BIG), t.big);
    SetWindowTextW(Child(hwnd, ID_EN), t.en);
    SetWindowTextW(Child(hwnd, ID_HELP), t.help);
    SetWindowTextW(Child(hwnd, ID_OPEN), t.openDir);
    SetWindowTextW(Child(hwnd, ID_FOOT), t.foot);
    SetWindowTextW(Child(hwnd, ID_LABEL_FONT), t.labelFont);
    SetWindowTextW(Child(hwnd, ID_GEN_FONT), t.btnGenFont);
    SetWindowTextW(Child(hwnd, ID_FONT_HINT), t.fontHint);
    SetWindowTextW(Child(hwnd, ID_GROUP_GAME), t.groupGame);
    SetWindowTextW(Child(hwnd, ID_GROUP_FONT), t.groupFont);
    SetWindowTextW(Child(hwnd, ID_GROUP_OPT), t.groupOptions);
    SetWindowTextW(Child(hwnd, ID_CHK_AUTOFONT), t.chkAutoFont);
    SetWindowTextW(Child(hwnd, ID_CHK_TRACE), t.chkTrace);
    SetWindowTextW(Child(hwnd, ID_CHK_OUTLINE), t.chkOutline);
    SetWindowTextW(Child(hwnd, ID_OPT_HINT), t.optionsHint);
    SendMessageW(Child(hwnd, ID_CHK_AUTOFONT), BM_SETCHECK,
                 _wcsicmp(g_fontGenMode, L"off") != 0 ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(Child(hwnd, ID_CHK_TRACE), BM_SETCHECK,
                 g_trace ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(Child(hwnd, ID_CHK_OUTLINE), BM_SETCHECK,
                 g_fmvOutline ? BST_CHECKED : BST_UNCHECKED, 0);

    // 下拉框项跟随语言，但不要触发 CBN_SELCHANGE 递归
    HWND combo = Child(hwnd, ID_COMBO_LANG);
    g_noLangEvent = true;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)t.langZh);
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)t.langEn);
    SendMessageW(combo, CB_SETCURSEL, g_lang, 0);

    // 游戏语言下拉框：列出 i18n/ 下实际存在的语言包
    HWND gcombo = Child(hwnd, ID_COMBO_GAME);
    SendMessageW(gcombo, CB_RESETCONTENT, 0, 0);
    if (g_langPacks.empty()) {
        SendMessageW(gcombo, CB_ADDSTRING, 0, (LPARAM)t.noLangPack);
    } else {
        int selected = 0;
        for (size_t i = 0; i < g_langPacks.size(); ++i) {
            SendMessageW(gcombo, CB_ADDSTRING, 0, (LPARAM)LangDisplayName(g_langPacks[i]));
            if (!_wcsicmp(g_langPacks[i], g_gameLang)) selected = (int)i;
        }
        SendMessageW(gcombo, CB_SETCURSEL, selected, 0);
    }

    // 字库字体下拉框：自动 + 预设 + 用户自定义路径（切语言时保留输入）。
    HWND fcombo = Child(hwnd, ID_COMBO_FONT);
    wchar_t keep[512];
    ReadFontChoice(fcombo, keep, 512);
    if (!keep[0]) wcscpy_s(keep, 512, g_fontChoice);
    SendMessageW(fcombo, CB_RESETCONTENT, 0, 0);
    SendMessageW(fcombo, CB_ADDSTRING, 0, (LPARAM)t.fontAuto);
    for (const FontPreset& p : kFontPresets)
        SendMessageW(fcombo, CB_ADDSTRING, 0, (LPARAM)p.label);
    int fsel = (int)SendMessageW(fcombo, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)keep);
    if (fsel == CB_ERR && keep[0]) {
        SendMessageW(fcombo, CB_INSERTSTRING, 0, (LPARAM)keep);
        fsel = 0;
    }
    if (fsel == CB_ERR) fsel = 1; // 默认宋体
    SendMessageW(fcombo, CB_SETCURSEL, fsel, 0);
    wcscpy_s(g_fontChoice, 512, keep);
    g_noLangEvent = false;

    InvalidateRect(hwnd, nullptr, TRUE);
}

static int CALLBACK BrowseCallback(HWND h, UINT msg, LPARAM /*lp*/, LPARAM data) {
    if (msg == BFFM_INITIALIZED)
        SendMessageW(h, BFFM_SETSELECTIONW, TRUE, data);
    return 0;
}

static void DoBrowse(HWND hwnd) {
    wchar_t current[MAX_PATH];
    GetWindowTextW(Child(hwnd, ID_EDIT_DIR), current, MAX_PATH);
    TrimTrailingSlash(current);

    BROWSEINFOW bi = {};
    bi.hwndOwner = hwnd;
    bi.lpszTitle = T().browseTitle;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_EDITBOX | BIF_NEWDIALOGSTYLE;
    bi.lParam = (LPARAM)current;
    bi.lpfn = BrowseCallback;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return;
    wchar_t sel[MAX_PATH];
    if (SHGetPathFromIDListW(pidl, sel)) {
        TrimTrailingSlash(sel);
        wcscpy_s(g_gameDir, MAX_PATH, sel);
        ScanLangPacks();
        SaveConfig();
        CheckReady();
        RefreshUI(hwnd);
    }
    CoTaskMemFree(pidl);
}

// 按用户选择的 TTF 全量重建当前语言包的字库。
static void DoGenerateFonts(HWND hwnd) {
    wchar_t typed[512];
    ReadFontChoice(Child(hwnd, ID_COMBO_FONT), typed, 512);
    wchar_t ttf[MAX_PATH];
    if (!ResolveFontChoice(typed, ttf, MAX_PATH)) {
        MessageBoxW(hwnd, T().errFontMissing, T().fontTitle, MB_ICONWARNING | MB_OK);
        return;
    }
    wcscpy_s(g_fontChoice, 512, typed);

    // 编辑框里手输的游戏目录也要生效
    wchar_t typedDir[MAX_PATH];
    GetWindowTextW(Child(hwnd, ID_EDIT_DIR), typedDir, MAX_PATH);
    TrimTrailingSlash(typedDir);
    if (wcscmp(typedDir, g_gameDir) != 0) {
        wcscpy_s(g_gameDir, MAX_PATH, typedDir);
        ScanLangPacks();
        CheckReady();
    }
    if (!g_ready || g_langPacks.empty()) {
        MessageBoxW(hwnd, T().errIncomplete, T().errTitle, MB_ICONWARNING | MB_OK);
        return;
    }

    wchar_t langDir[MAX_PATH];
    swprintf_s(langDir, MAX_PATH, L"%s\\i18n\\%s", g_gameDir, g_gameLang);

    // 同步写入 FontTtf，让以后启动时的自动补字沿用同一字体，风格才不会混。
    // 空串表示恢复默认的 simsun → simhei → msyh → arial 顺序。
    WritePrivateProfileStringW(L"Launcher", L"FontTtf", ttf, g_iniPath);
    SaveConfig();

    HCURSOR oldCur = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    FontGenResult r = FontGen_FromBase(langDir, g_iniPath);
    SetCursor(oldCur);

    wchar_t msg[768];
    if (!r.ok) {
        swprintf_s(msg, 768, L"%s", r.detail[0] ? r.detail : L"FAILED");
    } else if (r.fontsWritten == 0) {
        wcscpy_s(msg, 768, g_lang == 0
            ? L"没有生成任何字体，请查看 fontgen.log。"
            : L"No font was generated; see fontgen.log.");
    } else {
        swprintf_s(msg, 768, T().msgFontDoneFmt, r.fontsWritten, r.requiredCps);
    }
    MessageBoxW(hwnd, msg, T().fontTitle,
                r.ok ? MB_ICONINFORMATION : MB_ICONWARNING);
    RefreshUI(hwnd);
}

static void DoAction(HWND hwnd, int id) {
    switch (id) {
    case ID_BIG: {
        CheckReady();
        if (!g_ready) {
            MessageBoxW(hwnd, T().errIncomplete, T().errTitle, MB_ICONWARNING | MB_OK);
            return;
        }
        // 编辑框里手输的路径也要生效
        wchar_t typed[MAX_PATH];
        GetWindowTextW(Child(hwnd, ID_EDIT_DIR), typed, MAX_PATH);
        TrimTrailingSlash(typed);
        if (wcscmp(typed, g_gameDir) != 0) {
            wcscpy_s(g_gameDir, MAX_PATH, typed);
            ScanLangPacks();
            SaveConfig();
            CheckReady();
            RefreshUI(hwnd);
        }
        if (!g_ready) {
            MessageBoxW(hwnd, T().errIncomplete, T().errTitle, MB_ICONWARNING | MB_OK);
            return;
        }
        InjectResult r = LaunchInjected(hwnd);
        if (!r.ok) MessageBoxW(hwnd, r.msg, T().errLaunchTitle, MB_ICONERROR | MB_OK);
        break;
    }
    case ID_EN: {
        wchar_t typed[MAX_PATH];
        GetWindowTextW(Child(hwnd, ID_EDIT_DIR), typed, MAX_PATH);
        TrimTrailingSlash(typed);
        if (wcscmp(typed, g_gameDir) != 0) {
            wcscpy_s(g_gameDir, MAX_PATH, typed);
            ScanLangPacks();
            SaveConfig();
        }
        StartEnglish();
        break;
    }
    case ID_BROWSE:
        DoBrowse(hwnd);
        break;
    case ID_GEN_FONT:
        DoGenerateFonts(hwnd);
        break;
    case ID_HELP: {
        wchar_t path[MAX_PATH];
        swprintf_s(path, MAX_PATH, L"%s\\VC汉化说明.txt", g_gameDir);
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
            LauncherDir(path);
            wcscat_s(path, MAX_PATH, L"VC汉化说明.txt");
        }
        ShellExecuteW(nullptr, L"open", path, nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    case ID_OPEN:
        ShellExecuteW(nullptr, L"open", g_gameDir, nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
}

static HWND AddStatic(HWND parent, int id, const wchar_t* text, int x, int y, int w, int h, HFONT font, DWORD extra = 0) {
    HWND c = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT | extra,
                             x, y, w, h, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

static HWND AddButton(HWND parent, int id, const wchar_t* text, int x, int y, int w, int h, HFONT font) {
    HWND c = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                             x, y, w, h, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

static HWND AddGroupBox(HWND parent, int id, const wchar_t* text, int x, int y, int w, int h, HFONT font) {
    HWND c = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                             x, y, w, h, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

static HWND AddCheckbox(HWND parent, int id, const wchar_t* text, int x, int y, int w, int h, HFONT font) {
    HWND c = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                             x, y, w, h, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

static bool Checked(HWND hwnd, int id) {
    return SendMessageW(Child(hwnd, id), BM_GETCHECK, 0, 0) == BST_CHECKED;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_fontTitle = MakeFont(22, FW_BOLD, L"Microsoft YaHei UI");
        g_fontSub   = MakeFont(11, FW_NORMAL, L"Microsoft YaHei UI");
        g_fontBody  = MakeFont(11, FW_NORMAL, L"Microsoft YaHei UI");
        g_fontBtn   = MakeFont(13, FW_BOLD, L"Microsoft YaHei UI");
        g_fontSmall = MakeFont(10, FW_NORMAL, L"Microsoft YaHei UI");
        // TD 主题：亮绿横幅（与图标一致）
        g_bannerBrush = CreateSolidBrush(RGB(0, 200, 0));
        CheckReady();

        AddStatic(hwnd, ID_TITLE, L"", 0, 0, WIN_W - 16, 50, g_fontTitle, SS_CENTERIMAGE);
        AddStatic(hwnd, ID_SUB, L"", 0, 50, WIN_W - 16, 22, g_fontSub, SS_CENTERIMAGE);

        AddStatic(hwnd, ID_STATUS, L"", 24, 80, 480, 20, g_fontBody);

        // 游戏与语言
        AddGroupBox(hwnd, ID_GROUP_GAME, L"", 16, 108, 500, 118, g_fontBody);
        AddStatic(hwnd, ID_LABEL_DIR, L"", 28, 126, 76, 20, g_fontBody, SS_CENTERIMAGE);
        CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            110, 125, 300, 22, hwnd, (HMENU)(INT_PTR)ID_EDIT_DIR, nullptr, nullptr);
        SendMessageW(Child(hwnd, ID_EDIT_DIR), WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        AddButton(hwnd, ID_BROWSE, L"", 418, 124, 84, 24, g_fontSmall);

        AddStatic(hwnd, ID_INFO1, L"", 28, 144, 460, 14, g_fontSmall);
        AddStatic(hwnd, ID_INFO2, L"", 28, 158, 460, 14, g_fontSmall);

        AddStatic(hwnd, ID_LABEL_LANG, L"", 28, 180, 76, 20, g_fontBody, SS_CENTERIMAGE);
        HWND combo = CreateWindowExW(0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            110, 179, 170, 22, hwnd, (HMENU)(INT_PTR)ID_COMBO_LANG, nullptr, nullptr);
        SendMessageW(combo, WM_SETFONT, (WPARAM)g_fontBody, TRUE);

        AddStatic(hwnd, ID_LABEL_GAME, L"", 28, 202, 76, 20, g_fontBody, SS_CENTERIMAGE);
        HWND gcombo = CreateWindowExW(0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            110, 201, 250, 22, hwnd, (HMENU)(INT_PTR)ID_COMBO_GAME, nullptr, nullptr);
        SendMessageW(gcombo, WM_SETFONT, (WPARAM)g_fontBody, TRUE);

        // 字库
        AddGroupBox(hwnd, ID_GROUP_FONT, L"", 16, 234, 500, 80, g_fontBody);
        AddStatic(hwnd, ID_LABEL_FONT, L"", 28, 252, 76, 20, g_fontBody, SS_CENTERIMAGE);
        HWND fcombo = CreateWindowExW(0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWN | WS_VSCROLL,
            110, 251, 286, 22, hwnd, (HMENU)(INT_PTR)ID_COMBO_FONT, nullptr, nullptr);
        SendMessageW(fcombo, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        AddButton(hwnd, ID_GEN_FONT, L"", 404, 250, 104, 24, g_fontSmall);
        AddStatic(hwnd, ID_FONT_HINT, L"", 110, 274, 398, 16, g_fontSmall);
        AddCheckbox(hwnd, ID_CHK_AUTOFONT, L"", 28, 294, 460, 18, g_fontBody);

        // 运行选项（ini 开关直接映射为复选框）
        AddGroupBox(hwnd, ID_GROUP_OPT, L"", 16, 322, 500, 76, g_fontBody);
        AddCheckbox(hwnd, ID_CHK_TRACE, L"", 28, 338, 460, 18, g_fontBody);
        AddCheckbox(hwnd, ID_CHK_OUTLINE, L"", 28, 358, 460, 18, g_fontBody);
        AddStatic(hwnd, ID_OPT_HINT, L"", 28, 380, 460, 14, g_fontSmall);

        AddButton(hwnd, ID_BIG, L"", 24, 408, WIN_W - 48, 46, g_fontBtn);
        int third = (WIN_W - 48 - 16) / 3;
        AddButton(hwnd, ID_EN,   L"", 24, 454, third, 34, g_fontBody);
        AddButton(hwnd, ID_HELP, L"", 24 + third + 8, 454, third, 34, g_fontBody);
        AddButton(hwnd, ID_OPEN, L"", 24 + third * 2 + 16, 454, third, 34, g_fontBody);

        AddStatic(hwnd, ID_FOOT, L"", 0, 494, WIN_W - 16, 16, g_fontSmall, SS_CENTERIMAGE);
        ScanLangPacks();
        CheckReady();
        RefreshUI(hwnd);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wp;
        int id = GetDlgCtrlID((HWND)lp);
        if (id == ID_TITLE || id == ID_SUB) {
            SetBkMode(hdc, OPAQUE);
            SetBkColor(hdc, RGB(0, 200, 0));
            // 亮绿底上用深色文字，标题更重、副标题稍浅
            SetTextColor(hdc, id == ID_TITLE ? RGB(10, 34, 10) : RGB(18, 62, 18));
            return (LRESULT)g_bannerBrush;
        }
        SetBkMode(hdc, TRANSPARENT);
        if (id == ID_STATUS) SetTextColor(hdc, g_ready ? RGB(30, 140, 60) : RGB(190, 40, 40));
        else if (id == ID_FOOT || id == ID_FONT_HINT || id == ID_OPT_HINT) SetTextColor(hdc, RGB(130, 130, 130));
        else SetTextColor(hdc, RGB(70, 70, 70));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        // 复选框：勾选状态直接写回 ini（FontGen 保留 force/auto 语义，界面只切 auto/off）
        if (code == BN_CLICKED) {
            switch (id) {
            case ID_CHK_TRACE:
                g_trace = Checked(hwnd, ID_CHK_TRACE);
                SaveConfig();
                return 0;
            case ID_CHK_OUTLINE:
                g_fmvOutline = Checked(hwnd, ID_CHK_OUTLINE) ? 1 : 0;
                SaveConfig();
                return 0;
            case ID_CHK_AUTOFONT:
                wcscpy_s(g_fontGenMode, 32,
                         Checked(hwnd, ID_CHK_AUTOFONT) ? L"auto" : L"off");
                SaveConfig();
                return 0;
            }
        }
        if (id == ID_COMBO_LANG && code == CBN_SELCHANGE) {
            if (g_noLangEvent) return 0;
            int sel = (int)SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel <= 1 && sel != g_lang) {
                g_lang = sel;
                SaveConfig();
                RefreshUI(hwnd);
            }
            return 0;
        }
        if (id == ID_COMBO_FONT && (code == CBN_SELCHANGE || code == CBN_EDITCHANGE)) {
            if (g_noLangEvent) return 0;
            ReadFontChoice((HWND)lp, g_fontChoice, 512);
            SaveConfig();
            return 0;
        }
        if (id == ID_COMBO_GAME && code == CBN_SELCHANGE) {
            if (g_noLangEvent || g_langPacks.empty()) return 0;
            int sel = (int)SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < (int)g_langPacks.size()) {
                wcscpy_s(g_gameLang, 64, g_langPacks[sel]);
                SaveConfig();
                CheckReady();
                SetWindowTextW(Child(hwnd, ID_STATUS),
                               g_ready ? T().ready : T().notReady);
            }
            return 0;
        }
        DoAction(hwnd, id);
        return 0;
    }
    case WM_DESTROY:
        DeleteObject(g_fontTitle); DeleteObject(g_fontSub); DeleteObject(g_fontBody);
        DeleteObject(g_fontBtn); DeleteObject(g_fontSmall); DeleteObject(g_bannerBrush);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    // 隐藏命令行模式：td_launcher.exe --fontgen <语言包目录> [--force]
    // 供离线验证 / 批处理预生成字体使用，不启动界面和游戏。
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv) {
            if (argc >= 3 && _wcsicmp(argv[1], L"--fontgen") == 0) {
                bool rebuild = false, fromBase = false, force = false;
                for (int i = 3; i < argc; ++i) {
                    if (_wcsicmp(argv[i], L"--rebuild") == 0) rebuild = true;
                    else if (_wcsicmp(argv[i], L"--from-base") == 0) fromBase = true;
                    else if (_wcsicmp(argv[i], L"--force") == 0) force = true;
                }
                wchar_t ini[MAX_PATH] = { 0 };
                LauncherDir(ini);
                wcscat_s(ini, MAX_PATH, L"td_launcher.ini");
                FontGenResult fr = rebuild ? FontGen_Rebuild(argv[2], ini)
                                 : fromBase ? FontGen_FromBase(argv[2], ini)
                                            : FontGen_Ensure(argv[2], ini, force);
                LocalFree(argv);
                return fr.ok ? 0 : 2;
            }
            LocalFree(argv);
        }
    }

    const wchar_t* cls = L"RAChineseLauncherClass4";
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = cls;
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                 48, 48, LR_SHARED);
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                   16, 16, LR_SHARED);
    if (!RegisterClassExW(&wc)) return 1;

    LoadConfig();

    int sx = (GetSystemMetrics(SM_CXSCREEN) - WIN_W) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - WIN_H) / 2;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    HWND hwnd = CreateWindowExW(0, cls, T().winTitle,
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        sx, sy, WIN_W, WIN_H, nullptr, nullptr, hInst, nullptr);
    if (!hwnd) return 1;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
