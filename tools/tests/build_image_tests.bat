@echo off
rem Runs the DLL's signature / vtable / schema code against the real client.dll on disk (mapped, never executed).
rem Optional argument: path to client.dll
setlocal
set ROOT=%~dp0..\..
pushd "%ROOT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
if not exist bin\tests mkdir bin\tests
if not exist obj\image mkdir obj\image

cl /nologo /std:c++20 /EHa /O1 /MT /W3 /wd4244 /wd4267 /wd4305 /wd4100 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
  /I src /Fo:obj\image\ /Fe:bin\tests\image_tests.exe tools\tests\image_tests.cpp src\core\log.cpp src\core\memory.cpp src\sdk\game.cpp src\sdk\schema.cpp user32.lib
if errorlevel 1 (echo BUILD FAILED & popd & exit /b 1)

echo.
bin\tests\image_tests.exe %*
set RC=%ERRORLEVEL%
popd
exit /b %RC%
