#include "media.hpp"

#include "../core/log.hpp"
#include "icons.hpp"

#include <Windows.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#pragma comment(lib, "windowsapp.lib")

namespace ui::media {
namespace {

namespace wf = winrt::Windows::Foundation;
namespace wm = winrt::Windows::Media;
namespace wss = winrt::Windows::Storage::Streams;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus;

constexpr unsigned long long kWantedMs = 1500; // the player counts as on screen this long after it was last drawn
constexpr unsigned long long kHoldMs = 700;    // a button's effect is shown at once and kept this long, while the app catches up
constexpr unsigned kCallMs = 2000;             // the longest any call to the app may take

struct Queued {
    Command what;
    double seconds = 0.0; // Seek: where to
    bool flag = false;    // Shuffle: on or off
    Repeat repeat = Repeat::None;
};

std::mutex g_m;
std::condition_variable g_cv;
std::thread g_thread;
bool g_stop = false;
bool g_test = false;
Info g_info;                       // what the player shows (under g_m)
std::deque<Queued> g_cmds;         // the buttons pressed, for the helper (under g_m)
unsigned long long g_hold_until = 0; // (under g_m)
std::atomic<unsigned long long> g_wanted_at{0};

double seconds_of(wf::TimeSpan t) { return static_cast<double>(t.count()) / 1e7; }

// An async call to the app, waited for at most kCallMs (the app may hang): false when it did not finish (it is then cancelled).
template <typename Op>
bool finished(Op const& op) {
    if (op.wait_for(std::chrono::milliseconds(kCallMs)) == wf::AsyncStatus::Completed)
        return true;
    try {
        op.Cancel();
    } catch (...) {
    }
    return false;
}

std::vector<uint8_t> read_cover(wss::IRandomAccessStreamReference const& ref) {
    std::vector<uint8_t> out;
    if (!ref)
        return out;
    auto open = ref.OpenReadAsync();
    if (!finished(open))
        return out;
    const auto stream = open.GetResults();
    const uint64_t size = stream.Size();
    if (size == 0 || size > 8u * 1024u * 1024u)
        return out;
    wss::DataReader reader(stream);
    auto load = reader.LoadAsync(static_cast<uint32_t>(size));
    if (!finished(load))
        return out;
    out.resize(load.GetResults());
    reader.ReadBytes(out);
    return out;
}

uint64_t fnv1a(const std::vector<uint8_t>& b) {
    uint64_t h = 1469598103934665603ull;
    for (const uint8_t c : b)
        h = (h ^ c) * 1099511628211ull;
    return h;
}

void warn_once(const char* what, int32_t code) {
    static std::string last;
    char line[160];
    std::snprintf(line, sizeof(line), "media: %s failed (0x%08X)", what, static_cast<unsigned>(code));
    if (last != line)
        LOGW("%s", line);
    last = line;
}

// ---- the helper thread ---------------------------------------------------------------------------------------------------------------
struct Helper {
    GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
    unsigned long long next_manager = 0;
    std::string app_logged;
    // the cover: the track it belongs to, its picture name and bytes' hash; read again a little later (some apps hand the old one first)
    std::string track;
    std::string cover;
    uint64_t cover_hash = 0;
    bool cover_of_track = false;
    int cover_reads_left = 0;
    unsigned long long next_cover = 0;
    int cover_count = 0;
    int ticks = 0;
    std::string title, artist; // the last media properties read

    void run_command(GlobalSystemMediaTransportControlsSession const& s, const Queued& q) {
        switch (q.what) {
        case Command::TogglePlay: finished(s.TryTogglePlayPauseAsync()); break;
        case Command::Previous: finished(s.TrySkipPreviousAsync()); break;
        case Command::Next: finished(s.TrySkipNextAsync()); break;
        case Command::Shuffle: finished(s.TryChangeShuffleActiveAsync(q.flag)); break;
        case Command::Repeat: {
            const wm::MediaPlaybackAutoRepeatMode m = q.repeat == Repeat::Track  ? wm::MediaPlaybackAutoRepeatMode::Track
                                                      : q.repeat == Repeat::List ? wm::MediaPlaybackAutoRepeatMode::List
                                                                                 : wm::MediaPlaybackAutoRepeatMode::None;
            finished(s.TryChangeAutoRepeatModeAsync(m));
            break;
        }
        case Command::Seek: {
            const double start = seconds_of(s.GetTimelineProperties().StartTime());
            finished(s.TryChangePlaybackPositionAsync(static_cast<int64_t>((start + q.seconds) * 1e7)));
            break;
        }
        }
    }

    void read_cover_of(GlobalSystemMediaTransportControlsSession const& s, unsigned long long now) {
        auto op = s.TryGetMediaPropertiesAsync();
        if (!finished(op))
            return;
        const auto props = op.GetResults();
        if (!props)
            return;
        title = winrt::to_string(props.Title());
        artist = winrt::to_string(props.Artist());
        const std::string key = title + '\x1f' + artist;
        if (key != track) { // another track: its cover now, and twice more a little later
            track = key;
            cover_of_track = false;
            cover_reads_left = 3;
            next_cover = now;
        }
        if (cover_reads_left <= 0 || now < next_cover)
            return;
        --cover_reads_left;
        next_cover = now + (cover_reads_left == 2 ? 1500 : 3000);
        std::vector<uint8_t> bytes = read_cover(props.Thumbnail());
        if (bytes.empty()) {
            if (cover_reads_left == 0 && !cover_of_track && !cover.empty()) { // this track has none: the last one's goes
                icons::drop_image(cover);
                cover.clear();
                cover_hash = 0;
            }
            return;
        }
        cover_of_track = true;
        const uint64_t h = fnv1a(bytes);
        if (h == cover_hash)
            return;
        char name[48];
        std::snprintf(name, sizeof(name), "media/cover/%d", ++cover_count);
        icons::set_image(name, std::move(bytes));
        if (!cover.empty())
            icons::drop_image(cover);
        cover = name;
        cover_hash = h;
    }

    void read(GlobalSystemMediaTransportControlsSession const& s, Info& out, unsigned long long now) {
        out.session = true;
        out.app = winrt::to_string(s.SourceAppUserModelId());
        if (out.app != app_logged) {
            LOGI("media: reading what %s plays", out.app.c_str());
            app_logged = out.app;
        }
        const auto pb = s.GetPlaybackInfo();
        out.playing = pb.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
        const auto c = pb.Controls();
        out.can_toggle = c.IsPlayPauseToggleEnabled() || c.IsPlayEnabled() || c.IsPauseEnabled();
        out.can_prev = c.IsPreviousEnabled();
        out.can_next = c.IsNextEnabled();
        out.can_seek = c.IsPlaybackPositionEnabled();
        out.can_shuffle = c.IsShuffleEnabled();
        out.can_repeat = c.IsRepeatEnabled();
        if (const auto sh = pb.IsShuffleActive())
            out.shuffle = sh.Value();
        if (const auto rp = pb.AutoRepeatMode())
            out.repeat = rp.Value() == wm::MediaPlaybackAutoRepeatMode::Track  ? Repeat::Track
                         : rp.Value() == wm::MediaPlaybackAutoRepeatMode::List ? Repeat::List
                                                                               : Repeat::None;
        const auto tl = s.GetTimelineProperties();
        const double start = seconds_of(tl.StartTime());
        out.duration = std::max(seconds_of(tl.EndTime()) - start, 0.0);
        double pos = seconds_of(tl.Position()) - start;
        // the position is as of the time the app last said it: while playing, the time since then is added (when that time is sane)
        if (out.playing) {
            const double age = seconds_of(winrt::clock::now() - tl.LastUpdatedTime());
            if (age > 0.0 && age < 6.0 * 3600.0)
                pos += age;
        }
        out.position = std::max(pos, 0.0);
        out.at_ms = now;
        if (ticks++ % 2 == 0) // the title and the cover: twice a second is plenty
            read_cover_of(s, now);
        out.title = title;
        out.artist = artist;
        out.cover = cover;
    }

    void publish(const Info& info, unsigned long long now) {
        std::lock_guard<std::mutex> l(g_m);
        if (now < g_hold_until) { // a button was just pressed: what it did stays shown until the app has caught up
            Info held = info;
            held.playing = g_info.playing;
            held.shuffle = g_info.shuffle;
            held.repeat = g_info.repeat;
            held.position = g_info.position;
            held.at_ms = g_info.at_ms;
            g_info = held;
        } else {
            g_info = info;
        }
    }

    void run() {
        for (;;) {
            std::deque<Queued> cmds;
            {
                std::unique_lock<std::mutex> l(g_m);
                g_cv.wait_for(l, std::chrono::milliseconds(250), [] { return g_stop || !g_cmds.empty(); });
                if (g_stop)
                    return;
                cmds.swap(g_cmds);
            }
            const unsigned long long now = GetTickCount64();
            if (cmds.empty() && now - g_wanted_at.load() > kWantedMs)
                continue; // not on screen: nothing is read
            if (!manager) {
                if (now < next_manager)
                    continue;
                next_manager = now + 10000;
                try {
                    auto op = GlobalSystemMediaTransportControlsSessionManager::RequestAsync();
                    if (finished(op))
                        manager = op.GetResults();
                } catch (winrt::hresult_error const& e) {
                    warn_once("opening Windows' media controls", e.code());
                } catch (...) {
                }
                if (!manager)
                    continue;
                LOGI("media: Windows' media controls open");
            }
            try {
                const auto s = manager.GetCurrentSession();
                for (const Queued& q : cmds)
                    if (s)
                        run_command(s, q);
                Info info;
                if (s)
                    read(s, info, GetTickCount64());
                publish(info, GetTickCount64());
            } catch (winrt::hresult_error const& e) {
                warn_once("reading what plays", e.code());
            } catch (...) {
            }
        }
    }
};

void helper_main() {
    SetThreadDescription(GetCurrentThread(), L"doliprane media");
    bool apartment = false;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        apartment = true;
    } catch (...) {
    }
    {
        Helper h;
        h.run();
    } // every WinRT object goes before the apartment does
    winrt::clear_factory_cache();
    if (apartment)
        winrt::uninit_apartment();
}

Repeat next_repeat(Repeat r) { return r == Repeat::None ? Repeat::List : (r == Repeat::List ? Repeat::Track : Repeat::None); }

} // namespace

void request() {
    g_wanted_at = GetTickCount64();
    std::lock_guard<std::mutex> l(g_m);
    if (!g_test && !g_thread.joinable()) {
        g_stop = false;
        g_thread = std::thread(helper_main);
    }
}

Info snapshot() {
    std::lock_guard<std::mutex> l(g_m);
    return g_info;
}

void command(Command c, double seconds) {
    const unsigned long long now = GetTickCount64();
    std::lock_guard<std::mutex> l(g_m);
    Info& i = g_info;
    if (!i.session)
        return;
    Queued q{c, seconds};
    // shown at once (the helper's next read would only say so a moment later)
    switch (c) {
    case Command::TogglePlay:
        i.position = position_now(i, now);
        i.at_ms = now;
        i.playing = !i.playing;
        break;
    case Command::Seek:
        i.position = std::max(seconds, 0.0);
        i.at_ms = now;
        break;
    case Command::Shuffle: i.shuffle = q.flag = !i.shuffle; break;
    case Command::Repeat: i.repeat = q.repeat = next_repeat(i.repeat); break;
    case Command::Previous:
    case Command::Next: break;
    }
    g_hold_until = now + kHoldMs;
    if (g_test)
        return;
    g_cmds.push_back(q);
    g_cv.notify_one();
}

double position_now(const Info& info, unsigned long long now_ms) {
    double p = info.position;
    if (info.playing && now_ms > info.at_ms)
        p += static_cast<double>(now_ms - info.at_ms) / 1000.0;
    if (info.duration > 0.0 && p > info.duration)
        p = info.duration;
    return p < 0.0 ? 0.0 : p;
}

std::string clock_text(double seconds) {
    const long long t = seconds > 0.0 ? static_cast<long long>(seconds) : 0;
    char buf[24];
    if (t >= 3600)
        std::snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", t / 3600, (t / 60) % 60, t % 60);
    else
        std::snprintf(buf, sizeof(buf), "%lld:%02lld", t / 60, t % 60);
    return buf;
}

void shutdown() {
    {
        std::lock_guard<std::mutex> l(g_m);
        g_stop = true;
        g_cmds.clear();
    }
    g_cv.notify_all();
    if (g_thread.joinable())
        g_thread.join();
    std::lock_guard<std::mutex> l(g_m);
    g_info = {};
}

void set_for_tests(const Info& info) {
    std::lock_guard<std::mutex> l(g_m);
    g_test = true;
    g_info = info;
}

} // namespace ui::media
