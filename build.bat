@echo off
setlocal
set "ROOT=%~dp0"
set "MSVC=D:\Tools\System\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025"
set "SDK=C:\Program Files (x86)\Windows Kits\10"
set "SDKV=10.0.26100.0"
set "INCLUDE=%MSVC%\include;%SDK%\Include\%SDKV%\ucrt;%SDK%\Include\%SDKV%\um;%SDK%\Include\%SDKV%\shared;%SDK%\Include\%SDKV%\winrt;%SDK%\Include\%SDKV%\cppwinrt"
set "LIB=%MSVC%\lib\x64;%SDK%\Lib\%SDKV%\ucrt\x64;%SDK%\Lib\%SDKV%\um\x64"
set "CMAKEBIN=D:\Tools\System\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
set "NINJABIN=D:\Tools\System\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
set "PATH=%MSVC%\bin\Hostx64\x64;%SDK%\bin\%SDKV%\x64;%NINJABIN%;%CMAKEBIN%;%PATH%"

if not exist "%ROOT%build" mkdir "%ROOT%build"
cd /d "%ROOT%build"
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_RC_COMPILER="C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64/rc.exe" -DCMAKE_MT="C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64/mt.exe" "%ROOT%i18n_inject"
if errorlevel 1 goto :fail
ninja
if errorlevel 1 goto :fail
echo BUILD_OK
exit /b 0
:fail
echo BUILD_FAIL
exit /b 1
