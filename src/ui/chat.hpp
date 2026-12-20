#pragma once
// Lines in the game's chat, only on this PC (the chat's own client-side print, nothing is sent to the server): one when an edge bug
// hits, behind its option. The text is built as panorama markup with colours; it is
// handed to the chat on the game's main thread (panorama drops what other threads send).
//
//   FindHudElement     client.dll, CHud element by name: "E8 rel32 48 8B C8 B8" (CALL)
//   SendMessageClient  client.dll, the chat's print (chat, text, -1, &flags): "E8 rel32 33 D2 48 8D 4D ? FF 15 ..." (CALL)
//   The chat is CCSGO_HudVoiceStatus's element - 0x20 (the game's own call sites do the same). Checked on 1.41.9.0, 2026-10-15.

#include <string>

namespace ui::chat {

// Render thread, every frame: notices new edge bugs and queues their lines.
void tick();
// Any thread: a line (panorama markup allowed) for the chat, shown only on this PC.
void print(const std::string& text);
// `text` after the lines' prefix: "doliprane >> text" (panorama markup, the prefix greyish blue, the text light grey).
std::string prefixed(const std::string& text);

} // namespace ui::chat
