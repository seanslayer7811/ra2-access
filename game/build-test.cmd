@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cd /d "%~dp0.."
cl /nologo /c /std:c++latest /EHsc /O2 /MT /W0 /permissive /Zc:twoPhase- /DSYR_VER=2 /DNOMINMAX /Ivendor\yrpp-src\YRpp-master game\yrtest.cpp /Fobuild\game\yrtest.obj > build\game\test.log 2>&1
echo exit %errorlevel%
