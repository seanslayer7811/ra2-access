@echo off
rem Builds RA2AccessGame.dll (32-bit, Syringe hook DLL) into build\game.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cd /d "%~dp0.."
if not exist build\game mkdir build\game
set FLAGS=/nologo /c /std:c++latest /EHsc /O2 /MT /W0 /Gz /permissive /Zc:twoPhase- /DSYR_VER=2 /DHAS_EXCEPTIONS=0 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /D_WIN32_WINNT=0x0601 /Ivendor\YRpp
cl %FLAGS% game\ra2game.cpp /Fobuild\game\ra2game.obj > build\game\build.log 2>&1 || goto fail
if not exist build\game\StaticInits.obj (
  cl %FLAGS% vendor\YRpp\StaticInits.cpp /Fobuild\game\StaticInits.obj >> build\game\build.log 2>&1 || goto fail
)
link /nologo /DLL /OUT:build\game\RA2AccessGame.dll build\game\ra2game.obj build\game\StaticInits.obj user32.lib ole32.lib >> build\game\build.log 2>&1 || goto fail
echo ok
exit /b 0
:fail
echo failed
exit /b 1
