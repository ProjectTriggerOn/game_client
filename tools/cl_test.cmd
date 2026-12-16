@echo off
rem Compile a standalone Game/tests/*.cpp unit test with MSVC. The tests are
rem not in TriggerOn.vcxproj so they build and run without the game. Finds the
rem newest Visual Studio through vswhere, enters the x64 developer environment
rem and forwards every argument to cl. Test binaries and .obj files land in the
rem working directory and stay untracked.
rem
rem Usage, from the repository root:
rem   cmd /c "tools\cl_test.cmd Game\tests\test_x.cpp Core\x.cpp /Fe:_test_x.exe"
rem   _test_x.exe
rem
rem Non-zero exit as soon as vswhere, vcvars64.bat or cl fails.
setlocal

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo cl_test: vswhere.exe not found at "%VSWHERE%"
    exit /b 1
)

rem vswhere prints the installation path; `usebackq delims=` keeps paths with
rem spaces intact.
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
    echo cl_test: no Visual Studio installation found
    exit /b 1
)

rem vcvars64.bat (VS 2026) calls vswhere.exe unqualified and prints a spurious
rem "not recognized" error when the Installer directory is not on PATH. It is
rem already located above; put it on PATH so setup failures stay visible.
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"

call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo cl_test: vcvars64.bat failed
    exit /b 1
)

cl /nologo /std:c++17 /EHsc /W4 /I . %*
if errorlevel 1 exit /b 1
exit /b 0
