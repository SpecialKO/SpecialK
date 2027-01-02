@echo off
rem Builds hello_plugin64.dll / hello_plugin32.dll from a Visual Studio developer
rem   prompt (x64 or x86, matching the Special K you test with).
setlocal
set SDK=%~dp0..\..
set SK_INCLUDE=%SDK%\..\include
set OUT=%~dp0build\%VSCMD_ARG_TGT_ARCH%
if "%VSCMD_ARG_TGT_ARCH%"=="x64" (set DLL=hello_plugin64.dll) else (set DLL=hello_plugin32.dll)
if not exist "%OUT%" mkdir "%OUT%"

set CFLAGS=/nologo /c /std:c++20 /EHsc /MT /O2 /W3 /Zi /DUNICODE /D_UNICODE /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Fo"%OUT%\\" /Fd"%OUT%\\"

rem Plug-in code and the ImGui shim: the SDK headers only
cl %CFLAGS% /I"%SDK%\include" "%~dp0hello_plugin.cpp" "%SDK%\imgui_shim\sk_imgui_shim.cpp" "%SDK%\imgui_shim\sk_imgui_shim_gen.cpp" || exit /b 1

rem Special K's INI code: the compat headers first, then Special K's include folder
cl %CFLAGS% /I"%SDK%\ini\compat" /I"%SDK%\include" /I"%SK_INCLUDE%" "%~dp0hello_ini.cpp" "%SDK%\ini\sk_ini.cpp" "%SDK%\ini\sk_ini_compat.cpp" || exit /b 1

link /nologo /DLL /DEBUG /OPT:REF /DEF:"%~dp0hello_plugin.def" /OUT:"%OUT%\%DLL%" "%OUT%\*.obj" user32.lib || exit /b 1
copy /y "%~dp0plugin.json" "%OUT%\" >nul || exit /b 1
echo Built %OUT%\%DLL%
