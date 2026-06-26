@echo off
setlocal enabledelayedexpansion
REM ===========================================================================
REM  Test1_FollowTrivial - one-off setup (Windows)
REM  Clones JUCE (if missing), configures CMake, and builds the verification app.
REM  Re-runnable: safe to run again to reconfigure / rebuild.
REM
REM  Override the JUCE location with:  set JUCE_PATH=D:\path\to\juce
REM ===========================================================================
cd /d "%~dp0"

if "%JUCE_PATH%"=="" set "JUCE_PATH=C:\juce"

where git >nul 2>nul || (echo [error] git not found on PATH & exit /b 1)
where cmake >nul 2>nul || (echo [error] cmake not found on PATH & exit /b 1)

if not exist "%JUCE_PATH%\CMakeLists.txt" (
    echo [setup] Cloning JUCE 8.0.4 to "%JUCE_PATH%" ...
    git clone --depth 1 --branch 8.0.4 https://github.com/juce-framework/JUCE.git "%JUCE_PATH%" || (echo [error] JUCE clone failed & exit /b 1)
) else (
    echo [setup] JUCE found at "%JUCE_PATH%"
)

echo [setup] Configuring ...
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DTEST1_BUILD_APP=ON -DJUCE_PATH="%JUCE_PATH%" || (echo [error] configure failed & exit /b 1)

echo [setup] Building Test1_FollowTrivial (RelWithDebInfo) ...
cmake --build build --config RelWithDebInfo --target Test1_FollowTrivial || (echo [error] build failed & exit /b 1)

echo [setup] Done. Launch with run-test1.bat
endlocal
