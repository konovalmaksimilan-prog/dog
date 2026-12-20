#pragma once

namespace ui {

// The "inventory" tab of the menu: switch the inventory changer on, add skins / knives / gloves / agents / music kits, list and
// equip them. Draws into the current menu window (call between skin::begin_window and the tab bar).
void page_inventory();
// The screenshot tool: the inventory page shown (0 items ... 3 stickers).
void preview_select_inventory_page(int page);

} // namespace ui
