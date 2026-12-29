@echo off
rem build.cmd fetch           Dolphin and its submodules, at the pinned commit, with our patch
rem build.cmd player [jobs]   the player, into out\dolphin
rem build.cmd source          everything it's built from, in one archive in out
setlocal
cd /d "%~dp0\.."
if "%1"=="fetch" goto fetch
call .\env.cmd || exit /b 1
if "%1"=="player" goto player
if "%1"=="source" goto source
echo fetch, player or source
exit /b 1

:fetch
git submodule update --init --depth 1 dolphin/upstream || exit /b 1
git -C dolphin/upstream -c core.longpaths=true submodule update --init --recursive --depth 1 --jobs 8 || exit /b 1
git -C dolphin/upstream apply --reverse --check ../patches/0001-build-the-player.patch 2>nul && exit /b 0
git -C dolphin/upstream apply ../patches/0001-build-the-player.patch
exit /b

:player
rem No Qt, no self-update, nothing that reports or connects by itself. The C++ runtime is linked in.
set HERE=%CD:\=/%
if not exist build\dolphin\build.ninja cmake -S dolphin\upstream -B build\dolphin -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DCMAKE_POLICY_DEFAULT_CMP0091=NEW -DUSE_SYSTEM_LIBS=OFF ^
  -DDISTRIBUTOR=Hangouts -DPLAYER_DIR="%HERE%/dolphin/src" -DPLAYER_ROOT="%HERE%" ^
  -DENABLE_QT=OFF -DENABLE_NOGUI=OFF -DENABLE_CLI_TOOL=OFF -DENABLE_TESTS=OFF -DENABLE_ANALYTICS=OFF ^
  -DENABLE_AUTOUPDATE=OFF -DUSE_DISCORD_PRESENCE=OFF -DUSE_RETRO_ACHIEVEMENTS=OFF ^
  -DRC_CLIENT_SUPPORTS_RAINTEGRATION=OFF -DUSE_MGBA=OFF -DUSE_UPNP=OFF -DENABLE_LLVM=OFF ^
  -DENCODE_FRAMEDUMPS=OFF || exit /b 1
set JOBS=%2
if "%JOBS%"=="" set JOBS=8
start "" /belownormal /b /wait ninja -C build\dolphin -j %JOBS% hangouts-player-dolphin
if errorlevel 1 exit /b 1
if not exist out\dolphin mkdir out\dolphin
robocopy dolphin\upstream\Data\Sys out\dolphin\Sys /mir /njh /njs /ndl /nfl /np >nul
robocopy dolphin\upstream\LICENSES out\dolphin\LICENSES /mir /njh /njs /ndl /nfl /np >nul
copy /y dolphin\upstream\COPYING out\dolphin\COPYING >nul
copy /y build\dolphin\Binaries\hangouts-player-dolphin.exe out\dolphin\ >nul
exit /b

:source
if not exist out mkdir out
rem Every file git knows, Dolphin's submodules too, by name: a pattern could leave out one that's needed. Four
rem folders stay behind that this build doesn't use: ready-made libraries, and two libraries' tests, with file names this
rem tar can't read.
git -c core.quotepath=off ls-files --recurse-submodules >build\all.txt || exit /b 1
findstr /v /b /c:"dolphin/upstream/Externals/Qt/" /c:"dolphin/upstream/Externals/FFmpeg-bin/" ^
  /c:"dolphin/upstream/Externals/SFML/SFML/test/" /c:"dolphin/upstream/Externals/pugixml/pugixml/tests/" ^
  build\all.txt >build\source.txt
"%SystemRoot%\System32\tar.exe" -cJ --options xz:threads=8 -f out\hangouts-player-dolphin-%COMMIT%-source.tar.xz -T build\source.txt || exit /b 1
exit /b 0
