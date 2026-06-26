@echo off
setlocal enabledelayedexpansion
REM ===========================================================================
REM  Test1_FollowTrivial - build & run (Windows)
REM  First use: runs setup-test1.bat (clone JUCE + configure + build).
REM  Thereafter: incremental rebuild, then launch the app.
REM ===========================================================================
cd /d "%~dp0"

set "EXE=build\Test1_FollowTrivial\Test1_FollowTrivial_artefacts\RelWithDebInfo\Test1 Follow Trivial.exe"

if not exist "%EXE%" (
    echo [run] App not built yet - running first-time setup ...
    call "%~dp0setup-test1.bat" || exit /b 1
) else (
    echo [run] Rebuilding ^(incremental^) ...
    cmake --build build --config RelWithDebInfo --target Test1_FollowTrivial || (echo [error] build failed & exit /b 1)
)

if not exist "%EXE%" (echo [error] executable not found at "%EXE%" & exit /b 1)

echo [run] Launching "%EXE%"
start "" "%EXE%"
endlocal
