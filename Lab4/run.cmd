@echo off
rem Do not leak environment changes to the caller's terminal.
setlocal
rem If started from normal CMD, try to load the x64 Visual Studio tools.
where cl >nul 2>nul
if errorlevel 1 call :load_vs
rem Check the three actual build tools before invoking CMake.
where cl >nul 2>nul || goto :missing_tools
where cmake >nul 2>nul || goto :missing_tools
where ninja >nul 2>nul || goto :missing_tools

rem Run in the directory that holds CMakeLists.txt, shaders and textures.
pushd "%~dp0" || exit /b 1
rem Configure (or reuse the cache) with the debug preset.
cmake --preset debug || goto :failed
rem Build the C++ application AND compile all shaders with glslc.
cmake --build build-debug --parallel || goto :failed
rem Launch the executable while relative paths still resolve from the project root.
rem LAB 4: RUN THE SHADOW MAPPING EXECUTABLE.
".\build-debug\lab4-shadows.exe"
rem Report its exit code and return to the original directory.
set "lab_result=%errorlevel%"
popd
exit /b %lab_result%

:load_vs
rem vswhere finds regular and Insiders installations; use one with C++ tools.
set "lab_vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%lab_vswhere%" exit /b 1
for /f "usebackq delims=" %%V in (`"%lab_vswhere%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "lab_vs=%%V"
if not defined lab_vs exit /b 1
rem Set INCLUDE, LIB and PATH according to Visual Studio, then add its CMake and Ninja.
call "%lab_vs%\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 1
set "PATH=%lab_vs%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%lab_vs%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
exit /b 0

:missing_tools
echo Open the x64 Native Tools Command Prompt for Visual Studio and run run.cmd again.
echo In Visual Studio Installer, check Desktop development with C++ and C++ CMake tools for Windows.
exit /b 1

:failed
echo Build failed. See the first error above.
popd
exit /b 1
