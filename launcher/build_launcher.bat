@echo off
setlocal
set "MSVC=D:\Tools\System\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025"
set "SDK=C:\Program Files (x86)\Windows Kits\10"
set "SDKV=10.0.26100.0"
set "INCLUDE=%MSVC%\include;%SDK%\Include\%SDKV%\ucrt;%SDK%\Include\%SDKV%\um;%SDK%\Include\%SDKV%\shared"
set "LIB=%MSVC%\lib\x64;%SDK%\Lib\%SDKV%\ucrt\x64;%SDK%\Lib\%SDKV%\um\x64"
set "PATH=%MSVC%\bin\Hostx64\x64;%SDK%\bin\%SDKV%\x64;%PATH%"

cd /d "%~dp0"
copy /Y "..\build_fmt\vc_i18n_inject.dll" "vc_i18n_inject.dll" >nul
if errorlevel 1 goto :fail

rc /nologo /fo td_launcher.res td_launcher.rc
if errorlevel 1 goto :fail

cl /nologo /EHsc /O2 /DUNICODE /D_UNICODE /utf-8 /Fe:td_launcher.exe td_launcher.cpp universal.cpp fontgen.cpp td_launcher.res /link /SUBSYSTEM:WINDOWS shell32.lib user32.lib gdi32.lib ole32.lib
if errorlevel 1 goto :fail
echo BUILD_LAUNCHER_OK
exit /b 0
:fail
echo BUILD_LAUNCHER_FAIL
exit /b 1
