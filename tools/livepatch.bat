@echo off
setlocal

@REM Development build for live patching, see docs\live-patching.md
@REM
@REM   tools\livepatch.bat            Build SpecialK64.dll into build\LivePatch\bin
@REM   tools\livepatch.bat 32         Build SpecialK32.dll instead. "32 64" builds both
@REM   tools\livepatch.bat rebuild    From scratch
@REM   tools\livepatch.bat install    Build, then copy the DLL and PDB over the installed Special K

set __SK_TARGET=Build
set __SK_INSTALL=0
set __SK_BITS=

:sk_args
IF "%~1"=="" goto :sk_args_done
IF /I "%~1"=="rebuild" ( set "__SK_TARGET=Rebuild"
) ELSE IF /I "%~1"=="install" ( set "__SK_INSTALL=1"
) ELSE IF "%~1"=="32" ( set "__SK_BITS=%__SK_BITS% 32"
) ELSE IF "%~1"=="64" ( set "__SK_BITS=%__SK_BITS% 64"
) ELSE ( echo Unknown option "%~1". Use: 32, 64, rebuild, install
         exit /b 1 )
shift /1
goto :sk_args
:sk_args_done
IF NOT DEFINED __SK_BITS set "__SK_BITS=64"

@REM The Developer Command Prompt looks for vswhere.exe in PATH
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"

@REM Call the VS Developer Command Prompt if not already done
IF NOT DEFINED VSCMD_VER (
  FOR /f "usebackq delims=" %%i IN (`vswhere.exe -latest -property installationPath`) DO (
    IF EXIST "%%i\Common7\Tools\vsdevcmd.bat" call "%%i\Common7\Tools\vsdevcmd.bat" -no_logo
  )
)

FOR %%i IN ("%~dp0..") DO set "__SK_ROOT=%%~fi"
cd /D "%__SK_ROOT%"

set "__SK_BIN=%__SK_ROOT%\build\LivePatch\bin"
set "__SK_DEST=%USERPROFILE%\Documents\My Mods\SpecialK"

FOR %%b IN (%__SK_BITS%) DO (
  call :sk_build %%b || goto :sk_failed
)

IF %__SK_INSTALL% EQU 0 exit /b 0

FOR %%b IN (%__SK_BITS%) DO (
  copy /Y "%__SK_BIN%\SpecialK%%b.dll" "%__SK_DEST%\" >nul || goto :sk_in_use
  copy /Y "%__SK_BIN%\SpecialK%%b.pdb" "%__SK_DEST%\" >nul || goto :sk_in_use
)
echo Installed to %__SK_DEST%
exit /b 0

:sk_in_use
echo Could not copy to %__SK_DEST%. Close games and stop SKIF's injection service, then try again.
exit /b 1

:sk_failed
echo Build failed.
exit /b 1

:sk_build
set __SK_PLATFORM=x64
IF "%1"=="32" set __SK_PLATFORM=Win32
set "__SK_OBJ=%__SK_ROOT%\build\LivePatch\obj\%__SK_PLATFORM%"

@REM MSBuild wants a trailing backslash, which has to be doubled in front of a quote
set __SK_MSBUILD=msbuild -t:%__SK_TARGET% -p:Configuration=Release -p:Platform=%__SK_PLATFORM% -m -nologo -v:minimal "-p:SolutionDir=%__SK_ROOT%\\" "-p:ForceImportAfterCppTargets=%__SK_ROOT%\tools\livepatch.props" "-p:SK_LivePatchLibs=%__SK_OBJ%\lib\\"

@REM The libraries first, as copies of their own: the normal ones use link-time code generation
FOR %%p IN (
  "depends\derivative\SKinHook\build\libSKinHook.vcxproj"
  "depends\src\DirectXTex\DirectXTex_Desktop_2015.vcxproj"
  "depends\src\lzma\libzma\libzma.vcxproj"
) DO (
  %__SK_MSBUILD% %%p "-p:OutDir=%__SK_OBJ%\lib\\" "-p:IntDir=%__SK_OBJ%\%%~np\\" || exit /b 1
)

@REM sk-live compares edited source files with the ones that were compiled
FOR %%d IN (src include) DO (
  robocopy %%d "%__SK_OBJ%\%%d" /MIR /NJH /NJS /NFL /NDL /NP >nul
  IF ERRORLEVEL 8 exit /b 1
)

%__SK_MSBUILD% SpecialK.vcxproj "-p:OutDir=%__SK_BIN%\\" "-p:IntDir=%__SK_OBJ%\SpecialK\\" || exit /b 1

echo.
echo Built %__SK_BIN%\SpecialK%1.dll
exit /b 0
