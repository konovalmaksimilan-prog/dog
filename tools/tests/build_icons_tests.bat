@echo off
rem Builds and runs the item picture tests (src\ui\icons.cpp) against the installed game's files. Run from anywhere.
setlocal
set ROOT=%~dp0..\..
pushd "%ROOT%"

call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (echo could not set up the MSVC environment & exit /b 1)

if not exist bin\tests mkdir bin\tests
if not exist obj\iconstests mkdir obj\iconstests

cl /nologo /std:c++20 /EHa /O2 /MT /W3 /wd4244 /wd4267 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
  /I src /I third_party\imgui /Fo:obj\iconstests\ /Fe:bin\tests\icons_tests.exe tools\tests\icons_tests.cpp src\ui\icons.cpp ^
  d3d11.lib ole32.lib windowscodecs.lib user32.lib
if errorlevel 1 (echo BUILD FAILED & popd & exit /b 1)

echo.
if not exist bin\tests\shots mkdir bin\tests\shots
bin\tests\icons_tests.exe --dump bin\tests\shots
set RC=%ERRORLEVEL%
popd
exit /b %RC%
