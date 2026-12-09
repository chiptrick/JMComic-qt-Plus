@echo off
rem ---------------------------------------------------------------------------
rem Build the QML page layer (Windows / MinGW-w64 + Qt 6.12 + Ninja)
rem   build_win.bat            configure + build
rem   build_win.bat clean      wipe build dir first
rem NOTE: keep this file ASCII-only. cmd.exe parses .bat in the OEM codepage,
rem       UTF-8 Chinese comments break line parsing on zh-CN Windows.
rem ---------------------------------------------------------------------------
setlocal

set "HERE=%~dp0"
set "QTDIR=C:\Qt\6.12.0\mingw_64"
set "MINGW=C:\Qt\Tools\mingw1310_64"
set "CMAKE=C:\Qt\Tools\CMake_64\bin\cmake.exe"
set "NINJA=C:\Qt\Tools\Ninja\ninja.exe"
set "BUILD=%HERE%build"

if not defined JM_WITH_QUIC set "JM_WITH_QUIC=ON"
if not defined JM_QUIC_ROOT set "JM_QUIC_ROOT=C:\Users\WQ159\jmcomic-build\deps\quic-mingw"
if not defined JM_OPENSSL41_ROOT set "JM_OPENSSL41_ROOT=C:\Users\WQ159\jmcomic-build\deps\openssl41-mingw"

if not exist "%QTDIR%\bin\Qt6Core.dll" (
    echo [x] Qt not found: %QTDIR%
    exit /b 2
)

rem The toolchain needs its own bin dirs on PATH: gcc calls "as"/"ld" by bare
rem name, and cmake/ninja call them too. Do not rely on the caller's PATH.
set "PATH=%MINGW%\bin;%QTDIR%\bin;%PATH%"

if /i "%1"=="clean" if exist "%BUILD%" rmdir /s /q "%BUILD%"

"%CMAKE%" -S "%HERE%." -B "%BUILD%" -G Ninja ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_PREFIX_PATH=%QTDIR% ^
  -DCMAKE_C_COMPILER=%MINGW%/bin/gcc.exe ^
  -DCMAKE_CXX_COMPILER=%MINGW%/bin/g++.exe ^
  -DCMAKE_MAKE_PROGRAM=%NINJA% ^
  -DJM_WITH_QUIC=%JM_WITH_QUIC% ^
  -DJM_QUIC_ROOT=%JM_QUIC_ROOT% ^
  -DJM_OPENSSL41_ROOT=%JM_OPENSSL41_ROOT%
if errorlevel 1 exit /b 1

"%NINJA%" -C "%BUILD%"
if errorlevel 1 exit /b 1
echo [ok] %BUILD%\jmcomic_qml.exe
