#pragma once
// Discord rich presence (settings tab): what Discord shows on your profile while the game runs. Spoken to the Discord app running on
// this PC through its local pipe (\\.\pipe\discord-ipc-0 ... 9: a handshake with the application id, then SET_ACTIVITY), from a helper
// thread of its own: the render thread only hands it the wanted presence. Nothing goes over the network from here; the Discord app
// does that. Needs the id of a Discord application (discord.com/developers/applications).
#include <cstdint>
#include <string>
#include <vector>

namespace ui::discord {

struct Presence {
    std::string app_id;
    std::string details, state; // the two lines (2 ... 128 characters each, else left out)
    long long start = 0;        // unix seconds for the "elapsed" timer, 0 = none
    std::string large_image, large_text, small_image, small_text;
};

// Render thread: the presence to show (enabled false or no application id: none; whatever was shown is cleared). Cheap; the helper
// thread starts the first time it is enabled and sends at most every 5 s (Discord allows 5 updates in 20 s).
void set(const Presence& p, bool enabled);
// Stops the helper thread, clearing the presence first (before the DLL unloads; a moment at most).
void shutdown();
// What the helper thread is doing, for the menu: "off", "Discord is not running", "connected", "Discord: <its message>".
std::string status();

// ---- pieces, tested on their own ----------------------------------------------------------------------------------------------------
// {status}, {speed} and {name} replaced; `in_match` picks the status words, `speed` is shown only in a match.
std::string expand(const std::string& text, bool in_match, int speed, const std::string& name);
// A JSON string's contents (quotes, backslashes and control characters escaped; UTF-8 kept).
std::string json_escape(const std::string& s);
// The SET_ACTIVITY command for `p` (p == nullptr: clear the presence).
std::string activity_json(const Presence* p, unsigned long pid, int nonce);
// One IPC frame: opcode and length (little endian), then the JSON.
std::vector<uint8_t> frame(uint32_t opcode, const std::string& json);
// Tests: the pipes' name without the number (default \\.\pipe\discord-ipc-), and how often the helper looks (default 500 ms).
void set_pipe_base_for_tests(const std::wstring& base, unsigned poll_ms);

} // namespace ui::discord
