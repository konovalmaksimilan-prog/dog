// Reads what Windows says is playing through the media player's helper thread for a few seconds and prints it (never presses a
// button: whatever plays is left alone). Also checks the clock text and the position arithmetic.
#include "core/log.hpp"
#include "ui/media.hpp"

#include <Windows.h>

#include <cstdio>
#include <string>

static int g_fail = 0;
static void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++g_fail;
    }
}

int main(int argc, char** argv) {
    logger::init(argc > 1 ? argv[1] : "media_probe_log.txt");
    using namespace ui::media;

    check(clock_text(0) == "0:00", "clock 0");
    check(clock_text(65.9) == "1:05", "clock 65.9");
    check(clock_text(760) == "12:40", "clock 760");
    check(clock_text(3723) == "1:02:03", "clock 3723");
    Info i;
    i.playing = true;
    i.position = 10.0;
    i.duration = 12.0;
    i.at_ms = 1000;
    check(position_now(i, 2500) > 11.49 && position_now(i, 2500) < 11.51, "position while playing");
    check(position_now(i, 9000) == 12.0, "position kept inside the track");
    i.playing = false;
    check(position_now(i, 9000) == 10.0, "position while paused");

    const ULONGLONG until = GetTickCount64() + 4000;
    Info s;
    while (GetTickCount64() < until) {
        request();
        Sleep(100);
        s = snapshot();
        if (s.session && !s.title.empty() && !s.cover.empty())
            break;
    }
    if (s.session)
        std::printf("session: app '%s', '%s' by '%s', %s, %.1f / %.1f s, cover '%s', controls toggle %d prev %d next %d seek %d shuffle %d repeat %d\n",
                    s.app.c_str(), s.title.c_str(), s.artist.c_str(), s.playing ? "playing" : "paused", position_now(s, GetTickCount64()), s.duration,
                    s.cover.c_str(), s.can_toggle, s.can_prev, s.can_next, s.can_seek, s.can_shuffle, s.can_repeat);
    else
        std::printf("no media session (nothing plays): fine\n");
    shutdown();
    std::printf("helper stopped\n");
    logger::shutdown();
    std::printf(g_fail ? "%d FAILED\n" : "all media checks passed\n", g_fail);
    return g_fail ? 1 : 0;
}
