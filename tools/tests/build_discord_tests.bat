@echo off
rem Builds and runs the Discord rich presence tests against a fake Discord pipe (never the real one).
setlocal
set ROOT=%~dp0..\..
pushd "%ROOT%"

call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul

if not exist bin\tests mkdir bin\tests
if not exist obj\discord mkdir obj\discord

cl /nologo /MP /std:c++20 /EHa /O1 /MT /W3 /wd4244 /wd4267 /wd4100 /wd4996 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
  /I src /Fo:obj\discord\ /Fe:bin\tests\discord_tests.exe tools\tests\discord_tests.cpp src\ui\discord.cpp src\core\log.cpp user32.lib
if errorlevel 1 (echo BUILD FAILED & popd & exit /b 1)

bin\tests\discord_tests.exe "%CD%\bin\tests\discord_tests_log.txt"
set RC=%ERRORLEVEL%
popd
exit /b %RC%
