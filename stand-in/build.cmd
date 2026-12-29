@echo off
rem The player without an emulator, into out\stand-in. Needs dolphin\build.cmd fetch, for one header.
setlocal
cd /d "%~dp0\.."
call .\env.cmd || exit /b 1
if not exist out\stand-in mkdir out\stand-in
if not exist build\stand-in mkdir build\stand-in
cl /nologo /std:c++20 /EHsc /O2 /MT /utf-8 /W4 /DUNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN ^
  /Ibuild\generated /Ishell /external:Idolphin\upstream\Externals\picojson /external:W0 /Fobuild\stand-in\ ^
  /Feout\stand-in\hangouts-player-stand-in.exe shell\shell.cpp shell\lend.cpp stand-in\stand_in.cpp ^
  /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED /MANIFESTINPUT:shell\player.manifest ^
  user32.lib gdi32.lib shell32.lib d3d11.lib dxgi.lib ole32.lib
