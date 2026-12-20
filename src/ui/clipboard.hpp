#pragma once
// The Windows clipboard, owned by the game's window. ImGui's own version opens it without an owner, and then SetClipboardData can
// fail ("an owner of NULL makes SetClipboardData fail", the Win32 docs): copying did nothing in the game. Opening is retried a few
// times, because another program can hold the clipboard for a moment.
#include <string>

namespace ui::clipboard {

bool set_text(const std::string& utf8);
// "" when there is no text (or the clipboard could not be opened).
std::string get_text();

// Routes ImGui's clipboard (text fields, the colour picker's copy / paste) through the two above. Call after ImGui::CreateContext().
void install_for_imgui();

} // namespace ui::clipboard
