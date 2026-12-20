@echo off
rem Runs the world features' signature lookups (src\visuals\resolve.cpp) against the real game DLLs on disk (mapped, never executed)
rem and checks MinHook can hook every function the features hook.
setlocal
set ROOT=%~dp0..\..
pushd "%ROOT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
if not exist bin\tests mkdir bin\tests
if not exist obj\visimage mkdir obj\visimage

cl /nologo /std:c++20 /EHa /O1 /MT /W3 /wd4244 /wd4267 /wd4305 /wd4100 /wd4996 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
  /I src /I third_party\minhook\include /Fo:obj\visimage\ /Fe:bin\tests\visuals_image_tests.exe ^
  tools\tests\visuals_image_tests.cpp src\visuals\resolve.cpp src\features\spectate_resolve.cpp src\core\memory.cpp src\core\log.cpp ^
  third_party\minhook\src\buffer.c third_party\minhook\src\hook.c third_party\minhook\src\trampoline.c third_party\minhook\src\hde\hde64.c user32.lib
if errorlevel 1 (echo BUILD FAILED & popd & exit /b 1)

echo.
bin\tests\visuals_image_tests.exe
set RC=%ERRORLEVEL%
popd
exit /b %RC%
