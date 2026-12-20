@echo off
rem Builds and runs the inventory changer's logic tests against a fake game (no CS2 needed).
setlocal
set ROOT=%~dp0..\..
pushd "%ROOT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
if not exist bin\tests mkdir bin\tests
if not exist obj\invtests mkdir obj\invtests

set LL=src\inventory\ll
set LLS=%LL%\chadware2\features\skinchanger\econ_item_attribute_manager.cpp %LL%\chadware2\features\skinchanger\glove_changer.cpp ^
 %LL%\chadware2\features\skinchanger\item_schema.cpp %LL%\chadware2\features\skinchanger\knife_model_changer.cpp ^
 %LL%\chadware2\features\skinchanger\music_kit_changer.cpp %LL%\chadware2\features\skinchanger\randomizer.cpp ^
 %LL%\chadware2\features\skinchanger\skin_application.cpp %LL%\chadware2\features\skinchanger\skinchanger.cpp ^
 %LL%\chadware2\features\skinchanger\stattrak_tracker.cpp %LL%\chadware2\features\skinchanger\weapon_cosmetics.cpp ^
 %LL%\chadware2\features\unboxer\game_inventory.cpp %LL%\chadware2\interfaces\interfaces.cpp ^
 %LL%\chadware2\utils\memory\patternscan\patternscan.cpp %LL%\cs2\datatypes\cutlbuffer\cutlbuffer.cpp ^
 %LL%\cs2\datatypes\schema\ISchemaClass\ISchemaClass.cpp
cl /nologo /MP /std:c++20 /EHa /O1 /MT /W3 /wd4244 /wd4267 /wd4305 /wd4100 /wd4996 /wd4189 /wd4101 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
  /I src /I %LL% /I %LL%\chadware2 /I third_party\json /I third_party\minhook\include /Fo:obj\invtests\ /Fe:bin\tests\inventory_tests.exe ^
  tools\tests\inventory_tests.cpp src\inventory\inventory.cpp src\inventory\pro_presets.cpp src\core\log.cpp src\core\watchdog.cpp %LLS% ^
  %LL%\chadware2\utils\schema\schema.cpp third_party\minhook\src\buffer.c third_party\minhook\src\hook.c third_party\minhook\src\trampoline.c third_party\minhook\src\hde\hde64.c user32.lib
if errorlevel 1 (echo BUILD FAILED & popd & exit /b 1)

echo.
bin\tests\inventory_tests.exe
set RC=%ERRORLEVEL%
popd
exit /b %RC%
