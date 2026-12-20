@echo off
rem Builds and runs the media player probe: reads what Windows says is playing (never presses a button).
setlocal
set ROOT=%~dp0..\..
pushd "%ROOT%"

call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul

if not exist bin\tests mkdir bin\tests
if not exist obj\media mkdir obj\media

cl /nologo /MP /std:c++20 /EHa /O1 /MT /W3 /wd4244 /wd4267 /wd4100 /wd4996 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
  /I src /I third_party\imgui /Fo:obj\media\ /Fe:bin\tests\media_probe.exe tools\tests\media_probe.cpp src\ui\media.cpp src\ui\icons.cpp src\core\log.cpp ^
  user32.lib d3d11.lib ole32.lib windowscodecs.lib windowsapp.lib
if errorlevel 1 (echo BUILD FAILED & popd & exit /b 1)

bin\tests\media_probe.exe "%CD%\bin\tests\media_probe_log.txt"
set RC=%ERRORLEVEL%
popd
exit /b %RC%
