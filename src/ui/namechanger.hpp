#pragma once
// Name changer and clan tag (misc / other), the port of the user's clantag.txt. engine2.dll's setinfo console command is hooked (its
// handler, engine2.dll "40 55 41 57 48 8D 6C 24 ? 48 81 EC ? ? ? ? 45 33 FF": argc at +0x438, argv at +0x440): a "setinfo name ..."
// leaves with the name doliprane wants - the clan tag's text as it stands (clantag.hpp) before the name kept here, else before the
// player's own. setinfo refuses "name" (not a user-info convar): the jne after its flag test (A8 01 75 at the match + 19, jne at + 21)
// is made a jmp. On the game's main thread "setinfo name ..." is run through InputService_001 (vtable 25): at every step of the tag,
// and whenever the name the server shows is not the one kept (a new game comes with the Steam name again). Both off: the player's
// own name back. Unload: the own name back, then the byte (the hook goes with the others).
//
//   engine2.dll "85 C0 74 ? 48 8B 40 30 48 0F BA E0 0A 72 ? 48 C1 E8 09 A8 01 75" (the gate, in the same handler)

namespace ui::namechanger {

// Render thread: this name is kept (on every game, until reset_name; the text is cleaned: no quotes, semicolons or control characters,
// 31 characters at most). False when the engine could not be patched or the name is empty.
bool set_name(const char* name);
// Render thread: the player's own name again.
void reset_name();
// Any thread: a console command for the game's main thread (InputService_001). False when the service is missing.
bool run_command(const char* command);
// Render thread, every frame: the hooks once the name changer, the clan tag or a command needs them.
void tick();
// Unload: the own name back (waits a moment for the main thread), then the engine's byte.
void shutdown();

} // namespace ui::namechanger
