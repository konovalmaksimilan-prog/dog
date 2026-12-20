#pragma once
// The media player (hud tab): what Windows says is playing (its media controls: Spotify, a browser, the Windows player...), read
// through the WinRT media session manager on a helper thread of its own, and the commands the player's buttons give. The render thread
// never waits on it: it reads the snapshot the helper refreshes a few times a second and queues commands the helper carries out.
#include <string>

namespace ui::media {

enum class Repeat { None, Track, List };

struct Info {
    bool session = false;              // something is there to show
    std::string title, artist;         // UTF-8
    std::string app;                   // the app Windows names (e.g. "Spotify.exe")
    bool playing = false;
    double position = 0.0;             // seconds into the track, as of `at_ms`
    double duration = 0.0;             // seconds; 0 = unknown (no bar)
    unsigned long long at_ms = 0;      // GetTickCount64() when `position` was true
    bool can_toggle = false, can_prev = false, can_next = false, can_seek = false, can_shuffle = false, can_repeat = false;
    bool shuffle = false;
    Repeat repeat = Repeat::None;
    std::string cover;                 // the cover's picture name for icons::get ("" = none)
};

enum class Command { TogglePlay, Previous, Next, Shuffle, Repeat, Seek };

// While the player is on screen, every frame: the helper thread starts the first time and reads only while it is asked to.
void request();
Info snapshot();
// `seconds`: where to go, for Seek.
void command(Command c, double seconds = 0.0);
// Where the track is now: `position` plus the time since while it plays, kept inside the track.
double position_now(const Info& info, unsigned long long now_ms);
// "1:05", "12:40", "1:02:03".
std::string clock_text(double seconds);
// Stops the helper thread (before the DLL unloads); it takes a moment if a call to the app is under way.
void shutdown();
// Tests: a fixed snapshot instead of Windows' (no helper thread); commands then act on it as the helper would.
void set_for_tests(const Info& info);

} // namespace ui::media
