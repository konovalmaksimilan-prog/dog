@echo off
rem Builds and runs the closed-loop edge bug bench (falls past a box edge, no game needed). Arguments go to the bench: [falls] [noise] [seed]
setlocal
set ROOT=%~dp0..\..
pushd "%ROOT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
if not exist bin\tests mkdir bin\tests
if not exist obj\ebbench mkdir obj\ebbench

set SRCS=src\core\log.cpp src\core\watchdog.cpp src\core\memory.cpp src\sdk\game.cpp src\sdk\entities.cpp src\sdk\schema.cpp src\sdk\cvars.cpp src\sdk\subtick.cpp ^
 src\features\state.cpp src\features\movement.cpp src\features\jump_styles.cpp src\features\quickstop.cpp src\features\moonwalk.cpp src\features\aim.cpp src\features\legitbot.cpp ^
 src\features\edge.cpp src\features\graph.cpp src\features\jumpbug.cpp src\features\bhop.cpp src\features\autostrafe.cpp src\features\edgebug.cpp ^
 src\features\strafe_one.cpp src\features\fastladder.cpp src\features\pixelsurf.cpp src\features\pixelfinder.cpp src\features\blockbot.cpp src\config.cpp src\input.cpp tools\tests\esp_stub.cpp

cl /nologo /std:c++20 /EHa /O2 /MT /W3 /wd4244 /wd4267 /wd4305 /wd4100 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
  /I src /Fo:obj\ebbench\ /Fe:bin\tests\edgebug_bench.exe tools\tests\edgebug_bench.cpp %SRCS% user32.lib
if errorlevel 1 (echo BUILD FAILED & popd & exit /b 1)

echo.
bin\tests\edgebug_bench.exe %*
set RC=%ERRORLEVEL%
popd
exit /b %RC%
