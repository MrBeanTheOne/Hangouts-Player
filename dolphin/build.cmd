@echo off
rem build.cmd fetch           Dolphin and its submodules, at the pinned commit, with our patches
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
rem One after the other: some change the same file. With changes in it already it has them, or you're working on it: then it
rem stays as it is.
git -C dolphin/upstream diff --quiet HEAD || (echo dolphin\upstream has changes, and stays as it is& exit /b 0)
for %%p in (dolphin\patches\*.patch) do git -C dolphin/upstream apply ../patches/%%~nxp || exit /b 1
exit /b 0

:player
rem No Qt, no self-update, nothing that reports or connects by itself. The C++ runtime is linked in.
set HERE=%CD:\=/%
rem One library isn't in Dolphin's repo: its build gets it with Git. The source archive has it, without its Git folder,
rem and it's used from there. (The way round by src: Dolphin's script ignores this for the plain path.)
set CUBEB=
if exist dolphin\upstream\.FetchContent\cubeb if not exist dolphin\upstream\.FetchContent\cubeb\.git ^
  set CUBEB=-DFETCHCONTENT_SOURCE_DIR_CUBEB="%HERE%/dolphin/src/../upstream/.FetchContent/cubeb"
if not exist build\dolphin\build.ninja cmake -S dolphin\upstream -B build\dolphin -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DCMAKE_POLICY_DEFAULT_CMP0091=NEW -DUSE_SYSTEM_LIBS=OFF ^
  -DDISTRIBUTOR=Hangouts -DPLAYER_DIR="%HERE%/dolphin/src" -DPLAYER_ROOT="%HERE%" ^
  -DENABLE_QT=OFF -DENABLE_NOGUI=OFF -DENABLE_CLI_TOOL=OFF -DENABLE_TESTS=OFF -DENABLE_ANALYTICS=OFF ^
  -DENABLE_AUTOUPDATE=OFF -DUSE_DISCORD_PRESENCE=OFF -DUSE_RETRO_ACHIEVEMENTS=OFF ^
  -DRC_CLIENT_SUPPORTS_RAINTEGRATION=OFF -DUSE_MGBA=OFF -DUSE_UPNP=OFF -DENABLE_LLVM=OFF ^
  -DENCODE_FRAMEDUMPS=OFF %CUBEB% || exit /b 1
set JOBS=%2
if "%JOBS%"=="" set JOBS=8
start "" /belownormal /b /wait ninja -C build\dolphin -j %JOBS% hangouts-player-dolphin
if errorlevel 1 exit /b 1
if not exist out\dolphin\Sys\Resources mkdir out\dolphin\Sys\Resources
rem What goes with it, each line: where to, where from. Folders come first, they're made the same as their source.
for /f "usebackq eol=# tokens=1,2" %%a in ("dolphin\ships.txt") do (
  if exist "dolphin\%%b\" (
    robocopy "dolphin\%%b" "out\dolphin\%%a" /mir /njh /njs /ndl /nfl /np >nul
    if errorlevel 8 exit /b 1
  ) else (
    copy /y "dolphin\%%b" "out\dolphin\%%a" >nul || exit /b 1
  )
)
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
rem and the one that Dolphin's build got by itself (Git is told to ignore it)
echo dolphin/upstream/.FetchContent/cubeb>>build\source.txt
"%SystemRoot%\System32\tar.exe" -cJ --options xz:threads=8 --exclude dolphin/upstream/.FetchContent/cubeb/.git -f out\hangouts-player-dolphin-%COMMIT%-source.tar.xz -T build\source.txt || exit /b 1
exit /b 0
