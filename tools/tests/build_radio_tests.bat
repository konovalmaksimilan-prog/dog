@echo off
rem Builds and runs the radio's offline tests (the directory's JSON, URL-encoding, stream titles, favourites, the menu button's scripts).
rem "build_radio_tests.bat --live" also asks the real directory (radio-browser.info) and plays a station at volume 0 for a few seconds.
setlocal
set ROOT=%~dp0..\..
pushd "%ROOT%"

call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul

if not exist bin\tests mkdir bin\tests
if not exist obj\radio mkdir obj\radio

cl /nologo /MP /std:c++20 /EHa /O1 /MT /W3 /wd4244 /wd4267 /wd4100 /wd4996 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
  /I src /Fo:obj\radio\ /Fe:bin\tests\radio_tests.exe tools\tests\radio_tests.cpp src\ui\radio.cpp src\core\log.cpp user32.lib
if errorlevel 1 (echo BUILD FAILED & popd & exit /b 1)

bin\tests\radio_tests.exe %1
set RC=%ERRORLEVEL%
popd
exit /b %RC%
