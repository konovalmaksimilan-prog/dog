@echo off
rem Runs the inventory changer's resolvers (Lootline's scanners) against the real client.dll / panorama.dll / resourcesystem.dll
rem on disk. Maps them without executing anything.
setlocal
set ROOT=%~dp0..\..
pushd "%ROOT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
if not exist bin\tests mkdir bin\tests
if not exist obj\invimage mkdir obj\invimage

set LL=src\inventory\ll
cl /nologo /std:c++20 /EHa /O1 /MT /W3 /wd4244 /wd4267 /wd4305 /wd4100 /wd4996 /wd4189 /wd4101 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
  /I %LL% /I %LL%\chadware2 /I third_party\json /Fo:obj\invimage\ /Fe:bin\tests\inventory_image_tests.exe ^
  tools\tests\inventory_image_tests.cpp %LL%\chadware2\features\unboxer\game_inventory.cpp %LL%\chadware2\utils\memory\patternscan\patternscan.cpp user32.lib
if errorlevel 1 (echo BUILD FAILED & popd & exit /b 1)

echo.
bin\tests\inventory_image_tests.exe
set RC=%ERRORLEVEL%
popd
exit /b %RC%
