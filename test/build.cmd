@echo off
rem What quiet.py needs beside a player: a program that converts a lent picture as a share does.
setlocal
cd /d "%~dp0\.."
call .\env.cmd || exit /b 1
if not exist build\test mkdir build\test
cl /nologo /std:c++20 /EHsc /O2 /MT /W4 /DUNICODE /DNOMINMAX /Fobuild\test\ /Febuild\test\convert.exe test\convert.cpp ^
  d3d11.lib dxgi.lib dxguid.lib
