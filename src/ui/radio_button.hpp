#pragma once
// The radio's button in CS2's own main menu, next to "quit" (hud tab, "Radio button in CS2's menu"). On the game's main thread (the
// shared panorama per-frame hook) a panorama script, run in the main menu's context, puts a Button with the game's radio tower icon
// (icons/ui/rush_radio_win) into the top bar, just before MainMenuNavBarQuit, styled like its neighbours. A click there creates an
// empty marker panel inside it; the DLL looks for that marker each tenth of a second with the main menu panel's own child lookup
// (CUIPanel vtable +0x178, the call the game itself makes on that panel), takes it out again and opens the menu on the radio page.
//
// The main menu panel: client.dll "48 83 EC 28 48 8B 05 ? ? ? ? 48 8D 15 ? ? ? ? 48 8B 48 08 48 8B 01 FF 90 78 01 00 00 48 85 C0" loads its
// global (+7, rip-relative), the panel is at +8 of what it points at (checked on 1.41.9.0: unique, global client+0x25C03A8).
namespace ui::radio_button {

// Render thread, every frame: follows the setting (puts the button in or takes it out through the main-thread hook).
void tick();
// The game's main thread (a main-thread callback's `engine`): runs a panorama script in the main menu panel's context. False when
// the panel is not there (yet) or the script could not run.
bool run_in_main_menu(void* engine, const char* script);
// True once for each click on the button in CS2's menu.
bool take_click();
// Takes the button out of CS2's menu (waits a moment for the main thread to do it). Before the hooks go.
void shutdown();

// The panorama scripts, run in the main menu panel's context (tested for what they look for and make).
inline constexpr const char kInsertScript[] =
    "(function(){try{"
    "var root=$.GetContextPanel();if(!root||!root.IsValid())return;"
    "var quit=root.FindChildTraverse('MainMenuNavBarQuit');if(!quit||!quit.IsValid())return;"
    "var bar=quit.GetParent();if(!bar||!bar.IsValid())return;"
    "var b=bar.FindChildTraverse('DolipraneRadioButton');if(b&&b.IsValid())return;"
    "b=$.CreatePanel('Button',bar,'DolipraneRadioButton');"
    "b.AddClass('mainmenu-top-navbar__radio-iconbtn');"
    "var i=$.CreatePanel('Image',b,'DolipraneRadioIcon',{src:'s2r://panorama/images/icons/ui/rush_radio_win.vsvg'});"
    "i.AddClass('mainmenu-top-navbar__radio-btn__icon');"
    "try{i.SetImage('s2r://panorama/images/icons/ui/rush_radio_win.vsvg');}catch(e){}"
    "bar.MoveChildBefore(b,quit);"
    "b.SetPanelEvent('onactivate',function(){try{if(!b.FindChildTraverse('DolipraneRadioClicked')){"
    "var m=$.CreatePanel('Panel',b,'DolipraneRadioClicked');m.style.width='0px';m.style.height='0px';m.hittest=false;}}catch(e){}});"
    "b.SetPanelEvent('onmouseover',function(){try{UiToolkitAPI.ShowTextTooltip('DolipraneRadioButton','Radio');}catch(e){}});"
    "b.SetPanelEvent('onmouseout',function(){try{UiToolkitAPI.HideTextTooltip();}catch(e){}});"
    "}catch(e){}})();";

inline constexpr const char kRemoveScript[] =
    "(function(){try{var b=$.GetContextPanel().FindChildTraverse('DolipraneRadioButton');"
    "if(b&&b.IsValid()){b.DeleteAsync(0.0);}}catch(e){}})();";

inline constexpr const char kClearClickScript[] =
    "(function(){try{var m=$.GetContextPanel().FindChildTraverse('DolipraneRadioClicked');"
    "if(m&&m.IsValid()){m.DeleteAsync(0.0);}}catch(e){}})();";

} // namespace ui::radio_button
