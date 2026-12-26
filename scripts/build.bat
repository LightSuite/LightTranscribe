@echo off
rem Builds build\LightTranscribe.exe and its tests, runs them (also with AddressSanitizer), and checks the size.
setlocal
for %%I in ("%~dp0..") do set "ROOT=%%~fI"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VCVARS="
if exist "%VSWHERE%" for /f "usebackq tokens=*" %%V in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VCVARS=%%V\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
    echo error: Visual Studio C++ build tools not found
    exit /b 1
)
rem Not all the versions of Visual Studio have it: it may be in another one that is not the last.
set "ASAN="
for /f "usebackq tokens=*" %%V in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.ASAN -property installationPath`) do set "ASAN=%%V\VC\Auxiliary\Build\vcvars64.bat"
rem A long PATH plus the one of vcvars passes the limit of cmd, which then ends without a message.
set "PATH=%SystemRoot%\System32;%SystemRoot%;%SystemRoot%\System32\WindowsPowerShell\v1.0"
cd /d "%ROOT%"
if not exist build\obj mkdir build\obj
if not exist build\test mkdir build\test
if not exist build\asan mkdir build\asan
set "COMMON=/nologo /MP /std:c++17 /utf-8 /W4 /WX /EHsc /MT /Isrc /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00 /D_CRT_SECURE_NO_WARNINGS"
set "CORE=src\core\text.cpp src\core\resample.cpp src\core\ogg.cpp src\core\mp4.cpp"
if not exist "%ASAN%" goto no_asan
rem Without blocks: inside one, a failure can end with the code 0.
setlocal
call "%ASAN%" >nul 2>&1
cl %COMMON% /O1 /Zi /fsanitize=address %CORE% src\tests\tests.cpp /Fo:build\asan\ /Fd:build\asan\ /Fe:build\asan\tests.exe || exit /b 1
build\asan\tests.exe || exit /b 1
endlocal
echo ASAN_OK
goto build
:no_asan
echo AddressSanitizer is not installed: its tests were skipped
if defined CI exit /b 1
:build
call "%VCVARS%" >nul 2>&1
cl %COMMON% /O2 %CORE% src\tests\tests.cpp /Fo:build\test\ /Fe:build\test\tests.exe || exit /b 1
build\test\tests.exe || exit /b 1
rc /nologo /fo build\obj\app.res resources\app.rc || exit /b 1
cl %COMMON% /O2 /c src\core\resample.cpp /GL /Gy /guard:cf /Fo:build\obj\ || exit /b 1
cl %COMMON% /O1 /c /GL /Gy /guard:cf src\core\text.cpp src\core\ogg.cpp src\core\mp4.cpp src\platform\files.cpp src\platform\process.cpp src\platform\download.cpp src\platform\audio.cpp src\job.cpp src\ui\window.cpp src\main.cpp /Fo:build\obj\ || exit /b 1
link /nologo /LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO /guard:cf /CETCOMPAT /DEPENDENTLOADFLAG:0x800 /SUBSYSTEM:WINDOWS /NODEFAULTLIB:libucrt.lib /DEFAULTLIB:ucrt.lib /OUT:build\LightTranscribe.exe build\obj\*.obj build\obj\app.res kernel32.lib user32.lib gdi32.lib shell32.lib ole32.lib comctl32.lib comdlg32.lib winhttp.lib bcrypt.lib mfplat.lib mfreadwrite.lib mfuuid.lib propsys.lib || exit /b 1
for %%F in (build\LightTranscribe.exe) do set "SIZE=%%~zF"
echo LightTranscribe.exe: %SIZE% bytes
if %SIZE% GTR 512000 (
    echo error: larger than 500 KB
    exit /b 1
)
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test-exe.ps1 || exit /b 1
echo BUILD_OK
