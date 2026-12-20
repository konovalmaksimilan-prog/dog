@echo off
rem Builds the standalone overlay preview and writes screenshots (BMP) into bin\tests\shots.
setlocal
set ROOT=%~dp0..\..
pushd "%ROOT%"

call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul

if not exist bin\tests\shots mkdir bin\tests\shots
if not exist obj\preview mkdir obj\preview

set SRCS=src\core\log.cpp src\core\watchdog.cpp src\core\memory.cpp src\core\hooks.cpp src\sdk\game.cpp src\sdk\entities.cpp src\sdk\schema.cpp src\sdk\cvars.cpp src\sdk\subtick.cpp ^
 src\features\state.cpp src\features\movement.cpp src\features\jump_styles.cpp src\features\quickstop.cpp ^
 src\features\graph.cpp src\features\jumpbug.cpp src\features\bhop.cpp src\features\autostrafe.cpp src\features\edgebug.cpp src\features\edge.cpp src\features\fastladder.cpp src\features\pixelsurf.cpp src\features\pixelfinder.cpp src\features\blockbot.cpp src\esp\esp.cpp src\esp\esp_draw.cpp src\esp\chams.cpp src\esp\glow.cpp src\ui\hitlog.cpp src\visuals\model_changer.cpp src\visuals\weapon_models.cpp src\features\nades.cpp src\preview\preview.cpp src\config.cpp src\input.cpp src\ui\menu.cpp src\ui\inventory_page.cpp src\ui\world_page.cpp src\ui\visuals_page.cpp tools\tests\inventory_stub.cpp tools\tests\visuals_stub.cpp src\ui\skin.cpp src\ui\hud.cpp src\ui\indicators.cpp src\ui\dx11_backend.cpp src\ui\icons.cpp src\ui\watermark.cpp src\ui\media.cpp src\ui\discord.cpp src\ui\buddy.cpp src\ui\clipboard.cpp src\ui\radio.cpp src\ui\spectators.cpp src\ui\intel.cpp src\inventory\pro_presets.cpp ^
 third_party\imgui\imgui.cpp third_party\imgui\imgui_draw.cpp third_party\imgui\imgui_tables.cpp third_party\imgui\imgui_widgets.cpp ^
 third_party\imgui\imgui_impl_win32.cpp third_party\minhook\src\buffer.c third_party\minhook\src\hook.c third_party\minhook\src\trampoline.c third_party\minhook\src\hde\hde64.c

cl /nologo /MP /std:c++20 /EHa /O1 /MT /W3 /wd4244 /wd4267 /wd4305 /wd4100 /wd4996 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
  /I src /I third_party\imgui /I third_party\minhook\include /Fo:obj\preview\ /Fe:bin\tests\ui_preview.exe tools\tests\ui_preview.cpp %SRCS% ^
  user32.lib gdi32.lib d3d11.lib dxgi.lib dxguid.lib imm32.lib ole32.lib windowscodecs.lib windowsapp.lib
if errorlevel 1 (echo BUILD FAILED & popd & exit /b 1)

bin\tests\ui_preview.exe "%CD%\bin\tests\shots"
set RC=%ERRORLEVEL%
popd
exit /b %RC%
