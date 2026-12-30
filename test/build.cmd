@echo off
rem What quiet.py needs beside a player: a program that converts a lent picture as a share does. And room.exe, the
rem console's sockets in a room on their own: run it, it says what fails.
setlocal
cd /d "%~dp0\.."
call .\env.cmd || exit /b 1
if not exist build\test mkdir build\test
cl /nologo /std:c++20 /EHsc /O2 /MT /W4 /DUNICODE /DNOMINMAX /Fobuild\test\ /Febuild\test\convert.exe test\convert.cpp ^
  d3d11.lib dxgi.lib dxguid.lib || exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /MT /W4 /DUNICODE /DNOMINMAX /D_WINSOCK_DEPRECATED_NO_WARNINGS /Idolphin\upstream\Source\Core ^
  /Fobuild\test\ /Febuild\test\room.exe test\room.cpp ^
  ws2_32.lib
