@echo off
rem Builds and runs the custom weapon models' tests against a fake weapon (no CS2 needed).
setlocal
set ROOT=%~dp0..\..
pushd "%ROOT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
if not exist bin\tests mkdir bin\tests
if not exist obj\wmtests mkdir obj\wmtests

cl /nologo /std:c++20 /EHa /O2 /MT /W3 /wd4244 /wd4267 /wd4305 /wd4100 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
  /I src /Fo:obj\wmtests\ /Fe:bin\tests\weapon_models_tests.exe tools\tests\weapon_models_tests.cpp src\visuals\weapon_models.cpp ^
  src\core\log.cpp src\core\watchdog.cpp src\core\memory.cpp src\sdk\game.cpp src\sdk\entities.cpp src\sdk\schema.cpp src\sdk\cvars.cpp ^
  src\sdk\subtick.cpp src\config.cpp src\input.cpp tools\tests\inventory_stub.cpp src\inventory\pro_presets.cpp tools\tests\esp_stub.cpp user32.lib
if errorlevel 1 (echo BUILD FAILED & popd & exit /b 1)

echo.
bin\tests\weapon_models_tests.exe
set RC=%ERRORLEVEL%
popd
exit /b %RC%
