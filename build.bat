@echo off
setlocal
cd /d "%~dp0"

where cl >nul 2>nul
if not errorlevel 1 goto :build
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" ( echo ERROR: MSVC not found. & exit /b 1 )
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR ( echo ERROR: MSVC C++ tools not installed. & exit /b 1 )
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul

:build
if not exist obj mkdir obj
set MH=third_party\minhook
set REPRO=/Brepro /d1trimfile:"%CD%\\"

echo [1/5] MinHook
cl /nologo /c /O2 /MT /W3 %REPRO% /D_CRT_SECURE_NO_WARNINGS /I"%MH%\include" "%MH%\src\hook.c" "%MH%\src\buffer.c" "%MH%\src\trampoline.c" "%MH%\src\hde\hde64.c" /Foobj\
if errorlevel 1 exit /b 1

echo [2/5] Chromaless.dll
ml64 /nologo /c /Brepro /Foobj\oe_stub.obj src\runtime\oe_stub.asm
if errorlevel 1 exit /b 1
cl /nologo /O2 /EHa /utf-8 /std:c++17 /W3 /MT /LD %REPRO% /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS ^
  /I"%MH%\include" src\runtime\runtime.cpp obj\oe_stub.obj obj\hook.obj obj\buffer.obj obj\trampoline.obj obj\hde64.obj ^
  /Foobj\ /Fe:obj\Chromaless.dll ^
  /link /Brepro /NOIMPLIB /NOEXP d3d11.lib dxguid.lib user32.lib advapi32.lib synchronization.lib
if errorlevel 1 exit /b 1

echo [3/5] runtime hash
set "H="
for /f "skip=1 tokens=* delims=" %%h in ('certutil -hashfile obj\Chromaless.dll SHA256') do if not defined H set "H=%%h"
if not defined H ( echo ERROR: could not hash obj\Chromaless.dll & exit /b 1 )
set "H=%H: =%"
> obj\runtime_hash.h echo #pragma once
>> obj\runtime_hash.h echo #define CHR_RUNTIME_SHA256 L"%H%"
echo        %H%

echo [4/5] Chromaless.exe
rc /nologo /fo obj\app.res src\app\app.rc
if errorlevel 1 exit /b 1
set APPLIBS=user32.lib gdi32.lib comctl32.lib shell32.lib advapi32.lib ole32.lib oleaut32.lib taskschd.lib secur32.lib uxtheme.lib bcrypt.lib psapi.lib
cl /nologo /O2 /EHsc /utf-8 /std:c++17 /W3 /MT %REPRO% /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Iobj ^
  src\app\*.cpp obj\app.res /Foobj\ /Fe:obj\Chromaless.exe ^
  /link /Brepro /SUBSYSTEM:WINDOWS %APPLIBS%
if errorlevel 1 exit /b 1

echo [5/5] install
if not exist bin mkdir bin
copy /y obj\Chromaless.exe bin\Chromaless.exe >nul || ( echo ERROR: could not replace bin\Chromaless.exe. Exit Chromaless and run build.bat again. & rmdir /s /q obj & exit /b 1 )
copy /y obj\Chromaless.dll bin\Chromaless.dll >nul || ( echo ERROR: could not replace bin\Chromaless.dll. Run build.bat again. & rmdir /s /q obj & exit /b 1 )
if not exist bin\dwm_offsets.ini copy /y dwm_offsets.ini bin\ >nul || exit /b 1
rmdir /s /q obj

echo Done: bin\
dir /b bin
