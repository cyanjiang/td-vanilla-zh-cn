// 启动器内置：扫描语言包译文文件，自动为 CKF 字库补齐缺失字形。
// 不修改游戏 exe，不依赖上游源码；只读写 i18n/<语言包> 下的字体文件。
#ifndef VC_LAUNCHER_FONTGEN_H
#define VC_LAUNCHER_FONTGEN_H

#include <windows.h>

struct FontGenResult
{
    bool ok = true;          // 没有发生阻断性错误
    bool ran = false;        // 本次是否真正执行了扫描/写入
    int fontsScanned = 0;
    int fontsWritten = 0;
    int glyphsAdded = 0;
    int requiredCps = 0;     // 译文中出现的非 ASCII 码点数量
    wchar_t detail[512] = { 0 };
};

// langDir : i18n/<GameLang> 的绝对路径
// iniPath : td_launcher.ini 的绝对路径（FontGen / FontTtf 配置项）
// force   : 忽略签名缓存，强制重新扫描
FontGenResult FontGen_Ensure(const wchar_t* langDir, const wchar_t* iniPath, bool force);

// 以基准字库生成：把 <语言包>\font-base\fnt*.ckf 恢复为工作字库，再扫描译文
// 只补缺失的字形。字形大小与笔画粗细完全沿用基准点阵，不会被 TTF 重渲改变。
// 界面「生成字库」按钮走这条路径。
FontGenResult FontGen_FromBase(const wchar_t* langDir, const wchar_t* iniPath);

// 全量重建：用 TTF 重新渲染字库里的每一个字形（不只是缺字），
// 使整套字体风格与大小一致。默认优先级 simsun → simhei → msyh → arial。
// 仅命令行 --rebuild 使用，界面按钮不再调用。
FontGenResult FontGen_Rebuild(const wchar_t* langDir, const wchar_t* iniPath);

#endif // VC_LAUNCHER_FONTGEN_H
