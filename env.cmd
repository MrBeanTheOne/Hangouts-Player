@echo off
rem For the build scripts: which commit this is, and Visual Studio's tools. Run from this folder.
set COMMIT=
for /f "delims=" %%i in ('git describe --always --dirty --exclude "*"') do set COMMIT=%%i
if "%COMMIT%"=="" set COMMIT=unknown
if not exist build\generated mkdir build\generated
>build\generated\commit.new echo #define PLAYER_COMMIT "%COMMIT%"
fc /b build\generated\commit.new build\generated\commit.h >nul 2>&1 || copy /y build\generated\commit.new build\generated\commit.h >nul
del build\generated\commit.new
set VS=
for /f "delims=" %%i in ('"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -prerelease -property installationPath') do set VS=%%i
if "%VS%"=="" echo Visual Studio isn't here& exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
set PATH=%VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%
