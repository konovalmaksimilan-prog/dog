#include "radio.hpp"

#include "../core/log.hpp"

#include "../../third_party/json/json.hpp"

#include <Windows.h>
#include <winhttp.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Core.h>
#include <winrt/Windows.Media.Playback.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "windowsapp.lib")

namespace ui::radio {
namespace {

namespace wmp = winrt::Windows::Media::Playback;
namespace wmc = winrt::Windows::Media::Core;

// The directory's servers, tried in this order (all.api picks one of them by DNS).
constexpr const wchar_t* kHosts[] = {L"de1.api.radio-browser.info", L"all.api.radio-browser.info", L"de2.api.radio-browser.info", L"fi1.api.radio-browser.info"};
constexpr const wchar_t* kAgent = L"doliprane/1.0"; // the directory asks clients to name themselves
constexpr size_t kMaxBody = 8u << 20;
constexpr unsigned long long kTitleEveryMs = 20000; // how often the stream is asked what it plays
constexpr int kGenres = 150;

// ---- shared state (under g_m) ------------------------------------------------------------------------------------------------
std::mutex g_m;
std::condition_variable g_net_cv, g_player_cv;
std::thread g_net, g_player_thread;
bool g_started = false, g_stop = false, g_test = false;
std::atomic<uint32_t> g_rev{1};

Lists g_lists;
Results g_results;
Player g_player;

bool g_want_lists = false;
struct SearchReq {
    std::string name, country, genre;
};
std::optional<SearchReq> g_search_req;

enum class Cmd { None, Play, Stop };
Cmd g_cmd = Cmd::None;
Station g_cmd_station;
int g_volume = 50;
bool g_volume_dirty = true;
unsigned long long g_playing_since = 0; // when the stream reached "playing" (the title probe waits a little)
bool g_title_unsupported = false;       // the station sends no titles: not asked again

std::atomic<bool> g_failed{false};       // Windows' player said the stream failed (its event, any thread)
unsigned long long g_lists_tried_at = 0; // the directory did not answer: asked again after a while, not every frame

std::string g_folder = "C:\\doliprane_cs2";
std::vector<Station> g_favorites;
bool g_favorites_loaded = false;

// The request in progress on the network thread: shutdown closes it, which ends a blocking call at once.
std::mutex g_req_m;
HINTERNET g_active = nullptr;

void bump() { g_rev.fetch_add(1, std::memory_order_acq_rel); }

std::wstring widen(const std::string& s) {
    if (s.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0)
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string trim(std::string s) {
    const auto blank = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && blank(static_cast<unsigned char>(s.back())))
        s.pop_back();
    size_t i = 0;
    while (i < s.size() && blank(static_cast<unsigned char>(s[i])))
        ++i;
    return s.substr(i);
}

// ---- HTTP (WinHTTP, blocking, on the network thread) ---------------------------------------------------------------------------
HINTERNET session() {
    static HINTERNET s = nullptr;
    if (!s) {
        s = WinHttpOpen(kAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (s)
            WinHttpSetTimeouts(s, 5000, 5000, 5000, 8000);
    }
    return s;
}

void set_active(HINTERNET h) {
    std::lock_guard<std::mutex> l(g_req_m);
    g_active = h;
}

// Closes the request unless shutdown already did.
void close_active(HINTERNET h) {
    std::lock_guard<std::mutex> l(g_req_m);
    if (g_active == h) {
        WinHttpCloseHandle(h);
        g_active = nullptr;
    }
}

struct Url {
    std::wstring host, path;
    INTERNET_PORT port = 0;
    bool https = false;
};

bool crack(const std::string& url, Url& out) {
    const std::wstring w = widen(url);
    URL_COMPONENTS c{};
    c.dwStructSize = sizeof(c);
    c.dwHostNameLength = c.dwUrlPathLength = c.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(w.c_str(), static_cast<DWORD>(w.size()), 0, &c) || !c.lpszHostName)
        return false;
    out.host.assign(c.lpszHostName, c.dwHostNameLength);
    out.path.assign(c.lpszUrlPath ? c.lpszUrlPath : L"/", c.lpszUrlPath ? c.dwUrlPathLength : 1);
    if (c.lpszExtraInfo)
        out.path.append(c.lpszExtraInfo, c.dwExtraInfoLength);
    if (out.path.empty())
        out.path = L"/";
    out.port = c.nPort;
    out.https = c.nScheme == INTERNET_SCHEME_HTTPS;
    return true;
}

// Opens a GET; the caller reads and closes it (close_active). `headers`: extra request headers or null.
HINTERNET open_get(const Url& u, const wchar_t* headers, HINTERNET& connection) {
    connection = nullptr;
    HINTERNET s = session();
    if (!s)
        return nullptr;
    connection = WinHttpConnect(s, u.host.c_str(), u.port, 0);
    if (!connection)
        return nullptr;
    HINTERNET r = WinHttpOpenRequest(connection, L"GET", u.path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     u.https ? WINHTTP_FLAG_SECURE : 0);
    if (!r)
        return nullptr;
    set_active(r);
    if (!WinHttpSendRequest(r, headers ? headers : WINHTTP_NO_ADDITIONAL_HEADERS, headers ? static_cast<DWORD>(-1L) : 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(r, nullptr)) {
        close_active(r);
        return nullptr;
    }
    DWORD code = 0, size = sizeof(code);
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX);
    if (code != 200) {
        close_active(r);
        return nullptr;
    }
    return r;
}

// Reads up to `limit` bytes (all of the body when it is shorter).
bool read_body(HINTERNET r, std::string& out, size_t limit) {
    char buf[16384];
    for (;;) {
        DWORD got = 0;
        const DWORD want = static_cast<DWORD>(std::min(sizeof(buf), limit - out.size()));
        if (want == 0)
            return true;
        if (!WinHttpReadData(r, buf, want, &got))
            return false;
        if (got == 0)
            return true;
        out.append(buf, got);
    }
}

bool get_text(const Url& u, std::string& body) {
    body.clear();
    HINTERNET con = nullptr;
    HINTERNET r = open_get(u, nullptr, con);
    bool ok = false;
    if (r) {
        ok = read_body(r, body, kMaxBody);
        close_active(r);
    }
    if (con)
        WinHttpCloseHandle(con);
    return ok;
}

// A path of the directory's API, from the first server that answers (the one that last worked is tried first).
bool api_get(const std::string& path, std::string& body) {
    static int good = 0;
    for (int k = 0; k < 4; ++k) {
        const int i = (good + k) % 4;
        Url u;
        u.host = kHosts[i];
        u.path = widen(path);
        u.port = INTERNET_DEFAULT_HTTPS_PORT;
        u.https = true;
        if (get_text(u, body)) {
            good = i;
            return true;
        }
        std::lock_guard<std::mutex> l(g_m);
        if (g_stop)
            return false;
    }
    return false;
}

// What the stream says it plays: asks for its metadata (Icy-MetaData), skips one block of audio and reads the title after it.
// nullopt: the stream sends none (or could not be read).
std::optional<std::string> probe_title(const std::string& url) {
    Url u;
    if (!crack(url, u))
        return std::nullopt;
    HINTERNET con = nullptr;
    HINTERNET r = open_get(u, L"Icy-MetaData: 1\r\n", con);
    std::optional<std::string> title;
    if (r) {
        wchar_t value[32] = {};
        DWORD size = sizeof(value);
        if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CUSTOM, L"icy-metaint", value, &size, WINHTTP_NO_HEADER_INDEX)) {
            const long metaint = wcstol(value, nullptr, 10);
            if (metaint > 0 && metaint <= 262144) {
                std::string data;
                if (read_body(r, data, static_cast<size_t>(metaint) + 1) && data.size() == static_cast<size_t>(metaint) + 1) {
                    const size_t len = static_cast<unsigned char>(data.back()) * 16u;
                    std::string meta;
                    if (len == 0 || (read_body(r, meta, len) && meta.size() == len))
                        title = stream_title(meta);
                }
            }
        }
        close_active(r);
    }
    if (con)
        WinHttpCloseHandle(con);
    return title;
}

// ---- the network thread: the directory, then the stream's titles -------------------------------------------------------------------
void net_main() {
    unsigned long long next_title = 0;
    for (;;) {
        bool lists = false;
        std::optional<SearchReq> req;
        Station playing;
        bool want_title = false;
        {
            std::unique_lock<std::mutex> l(g_m);
            g_net_cv.wait_for(l, std::chrono::milliseconds(500), [] { return g_stop || g_want_lists || g_search_req.has_value(); });
            if (g_stop)
                return;
            lists = g_want_lists;
            g_want_lists = false;
            req = std::move(g_search_req);
            g_search_req.reset();
            const unsigned long long now = GetTickCount64();
            want_title = g_player.status == Status::Playing && !g_player.station.hls && !g_title_unsupported && now >= next_title &&
                         now - g_playing_since > 1500;
            if (want_title)
                playing = g_player.station;
        }
        if (lists) {
            std::string a, b;
            std::vector<Choice> countries, genres;
            const bool ok = api_get("/json/countries?order=name&hidebroken=true", a) && parse_choices(a, true, countries) &&
                            api_get("/json/tags?order=stationcount&reverse=true&hidebroken=true&limit=400", b) && parse_choices(b, false, genres);
            std::sort(countries.begin(), countries.end(), [](const Choice& x, const Choice& y) { return _stricmp(x.name.c_str(), y.name.c_str()) < 0; });
            if (genres.size() > static_cast<size_t>(kGenres))
                genres.resize(kGenres);
            std::lock_guard<std::mutex> l(g_m);
            g_lists.loading = false;
            g_lists.ready = ok;
            g_lists.failed = !ok;
            if (ok) {
                g_lists.countries = std::move(countries);
                g_lists.genres = std::move(genres);
            }
            bump();
            if (!ok)
                LOGW("radio: the station directory did not answer (countries / genres)");
        }
        if (req) {
            std::string path = "/json/stations/search?limit=300&hidebroken=true&order=clickcount&reverse=true";
            if (!req->name.empty())
                path += "&name=" + url_encode(req->name);
            if (!req->country.empty())
                path += "&countrycode=" + url_encode(req->country);
            if (!req->genre.empty())
                path += "&tag=" + url_encode(req->genre) + "&tagExact=true";
            std::string body;
            std::vector<Station> found;
            const bool ok = api_get(path, body) && parse_stations(body, found);
            std::lock_guard<std::mutex> l(g_m);
            if (!g_search_req) { // a newer search would replace this one anyway
                g_results.searching = false;
                g_results.failed = !ok;
                if (ok)
                    g_results.stations = std::move(found);
                bump();
            }
        }
        if (want_title) {
            const std::optional<std::string> t = probe_title(playing.url);
            next_title = GetTickCount64() + kTitleEveryMs;
            std::lock_guard<std::mutex> l(g_m);
            if (g_player.station.uuid == playing.uuid) {
                if (!t)
                    g_title_unsupported = true;
                else if (*t != g_player.title)
                    g_player.title = *t;
                bump();
            }
        }
    }
}

// ---- the player thread: Windows' media player ------------------------------------------------------------------------------------------
void player_main() {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
    }
    wmp::MediaPlayer mp{nullptr};
    std::atomic<bool>& failed = g_failed;
    try {
        mp = wmp::MediaPlayer();
        mp.CommandManager().IsEnabled(false); // not in Windows' media flyout (nor in the hud's media player)
        mp.AudioCategory(wmp::MediaPlayerAudioCategory::Media);
        mp.MediaFailed([](auto&&, wmp::MediaPlayerFailedEventArgs const&) { g_failed = true; });
    } catch (...) {
        LOGE("radio: Windows' media player could not be made - the radio cannot play");
        mp = nullptr;
    }
    bool want_play = false;
    unsigned long long stalled_since = 0;
    for (;;) {
        Cmd cmd = Cmd::None;
        Station station;
        int volume = -1;
        {
            std::unique_lock<std::mutex> l(g_m);
            g_player_cv.wait_for(l, std::chrono::milliseconds(250), [] { return g_stop || g_cmd != Cmd::None || g_volume_dirty; });
            if (g_stop)
                break;
            cmd = g_cmd;
            g_cmd = Cmd::None;
            station = g_cmd_station;
            if (g_volume_dirty) {
                volume = g_volume;
                g_volume_dirty = false;
            }
        }
        if (!mp) {
            if (cmd == Cmd::Play) {
                std::lock_guard<std::mutex> l(g_m);
                g_player.station = station;
                g_player.status = Status::Failed;
                bump();
            }
            continue;
        }
        try {
            if (volume >= 0)
                mp.Volume(std::clamp(volume, 0, 100) / 100.0);
            if (cmd == Cmd::Stop) {
                want_play = false;
                mp.Pause();
                mp.Source(nullptr);
                std::lock_guard<std::mutex> l(g_m);
                g_player.status = Status::Stopped;
                g_player.title.clear();
                bump();
            } else if (cmd == Cmd::Play) {
                failed = false;
                mp.Pause();
                mp.Source(wmc::MediaSource::CreateFromUri(winrt::Windows::Foundation::Uri(widen(station.url))));
                mp.Play();
                want_play = true;
                stalled_since = 0;
                std::lock_guard<std::mutex> l(g_m);
                g_player.station = station;
                g_player.status = Status::Connecting;
                g_player.title.clear();
                g_title_unsupported = false;
                bump();
                LOGI("radio: tuning in to \"%s\" (%s, %s %d kbps)", station.name.c_str(), station.country.c_str(), station.codec.c_str(), station.bitrate);
            }
            if (want_play) {
                const auto state = mp.PlaybackSession().PlaybackState();
                Status s = Status::Connecting;
                const unsigned long long now = GetTickCount64();
                if (failed) {
                    s = Status::Failed;
                    want_play = false;
                } else if (state == wmp::MediaPlaybackState::Playing) {
                    s = Status::Playing;
                    stalled_since = 0;
                } else if (state == wmp::MediaPlaybackState::Paused || state == wmp::MediaPlaybackState::None) {
                    if (!stalled_since)
                        stalled_since = now;
                    if (now - stalled_since > 8000) { // the stream ended or never started
                        s = Status::Failed;
                        want_play = false;
                    }
                }
                std::lock_guard<std::mutex> l(g_m);
                if (g_player.status != s) {
                    if (s == Status::Playing)
                        g_playing_since = now;
                    if (s == Status::Failed)
                        LOGW("radio: \"%s\" could not be played", g_player.station.name.c_str());
                    g_player.status = s;
                    bump();
                }
            }
        } catch (...) {
            want_play = false;
            std::lock_guard<std::mutex> l(g_m);
            g_player.status = Status::Failed;
            bump();
        }
    }
    try {
        if (mp) {
            mp.Pause();
            mp.Source(nullptr);
            mp.Close();
        }
    } catch (...) {
    }
}

void start_locked() {
    if (g_started || g_test || g_stop)
        return;
    g_started = true;
    g_net = std::thread(net_main);
    g_player_thread = std::thread(player_main);
}

// ---- favourites ------------------------------------------------------------------------------------------------------------------
std::string favorites_path() { return g_folder + "\\radio_favorites.txt"; }

std::string clean_field(std::string s) {
    for (char& c : s)
        if (c == '\t' || c == '\n' || c == '\r')
            c = ' ';
    return s;
}

void load_favorites_locked() {
    if (g_favorites_loaded)
        return;
    g_favorites_loaded = true;
    FILE* f = nullptr;
    if (fopen_s(&f, favorites_path().c_str(), "rb") != 0 || !f)
        return;
    std::string text;
    char buf[4096];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        text.append(buf, n);
    fclose(f);
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        std::vector<std::string> p;
        size_t s = 0;
        for (;;) {
            const size_t t = line.find('\t', s);
            p.push_back(line.substr(s, t == std::string::npos ? std::string::npos : t - s));
            if (t == std::string::npos)
                break;
            s = t + 1;
        }
        if (p.size() < 3 || p[0].empty() || p[2].empty())
            continue;
        Station st;
        st.uuid = p[0];
        st.name = p[1];
        st.url = p[2];
        if (p.size() > 3) st.country = p[3];
        if (p.size() > 4) st.countrycode = p[4];
        if (p.size() > 5) st.codec = p[5];
        if (p.size() > 6) st.bitrate = atoi(p[6].c_str());
        if (p.size() > 7) st.hls = p[7] == "1";
        if (p.size() > 8) st.tags = p[8];
        g_favorites.push_back(std::move(st));
    }
}

void save_favorites_locked() {
    CreateDirectoryA(g_folder.c_str(), nullptr);
    FILE* f = nullptr;
    if (fopen_s(&f, favorites_path().c_str(), "wb") != 0 || !f)
        return;
    for (const Station& s : g_favorites)
        fprintf(f, "%s\t%s\t%s\t%s\t%s\t%s\t%d\t%d\t%s\n", clean_field(s.uuid).c_str(), clean_field(s.name).c_str(), clean_field(s.url).c_str(),
                clean_field(s.country).c_str(), clean_field(s.countrycode).c_str(), clean_field(s.codec).c_str(), s.bitrate, s.hls ? 1 : 0,
                clean_field(s.tags).c_str());
    fclose(f);
}

} // namespace

// ---- parsing (tested) --------------------------------------------------------------------------------------------------------------
std::string url_encode(const std::string& s) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

bool parse_stations(const std::string& json, std::vector<Station>& out) {
    out.clear();
    const nlohmann::json j = nlohmann::json::parse(json, nullptr, false);
    if (j.is_discarded() || !j.is_array())
        return false;
    for (const auto& e : j) {
        if (!e.is_object())
            continue;
        try {
            Station s;
            const auto text = [&](const char* k) { return e.contains(k) && e[k].is_string() ? trim(e[k].get<std::string>()) : std::string(); };
            s.uuid = text("stationuuid");
            s.name = text("name");
            s.url = text("url_resolved");
            if (s.url.empty())
                s.url = text("url");
            s.country = text("country");
            s.countrycode = text("countrycode");
            s.tags = text("tags");
            s.codec = text("codec");
            if (e.contains("bitrate") && e["bitrate"].is_number())
                s.bitrate = e["bitrate"].get<int>();
            if (e.contains("hls") && e["hls"].is_number())
                s.hls = e["hls"].get<int>() != 0;
            if (s.url.rfind("http", 0) != 0 || s.name.empty() || s.uuid.empty())
                continue; // nothing Windows' player could open
            out.push_back(std::move(s));
        } catch (...) {
        }
    }
    return true;
}

bool parse_choices(const std::string& json, bool countries, std::vector<Choice>& out) {
    out.clear();
    const nlohmann::json j = nlohmann::json::parse(json, nullptr, false);
    if (j.is_discarded() || !j.is_array())
        return false;
    for (const auto& e : j) {
        if (!e.is_object())
            continue;
        try {
            Choice c;
            c.name = e.contains("name") && e["name"].is_string() ? trim(e["name"].get<std::string>()) : std::string();
            c.stations = e.contains("stationcount") && e["stationcount"].is_number() ? e["stationcount"].get<int>() : 0;
            if (countries)
                c.key = e.contains("iso_3166_1") && e["iso_3166_1"].is_string() ? e["iso_3166_1"].get<std::string>() : std::string();
            else
                c.key = c.name;
            if (c.name.empty() || c.key.empty() || c.stations <= 0)
                continue;
            if (!countries) { // genres: the menu's font shows plain letters; one-letter and very long tags are noise
                bool plain = c.name.size() >= 2 && c.name.size() <= 24;
                for (const unsigned char ch : c.name)
                    plain = plain && ch >= 0x20 && ch < 0x7F;
                if (!plain)
                    continue;
            }
            out.push_back(std::move(c));
        } catch (...) {
        }
    }
    return true;
}

std::string stream_title(const std::string& meta) {
    const std::string key = "StreamTitle='";
    const size_t at = meta.find(key);
    if (at == std::string::npos)
        return {};
    const size_t from = at + key.size();
    size_t end = meta.find("';", from);
    if (end == std::string::npos)
        end = meta.find('\'', from);
    if (end == std::string::npos)
        end = meta.find('\0', from);
    return trim(meta.substr(from, end == std::string::npos ? std::string::npos : end - from));
}

// ---- requests (render thread) ------------------------------------------------------------------------------------------------------
void request_lists() {
    std::lock_guard<std::mutex> l(g_m);
    if (g_test || g_lists.ready || g_lists.loading)
        return;
    const unsigned long long now = GetTickCount64();
    if (g_lists.failed && now - g_lists_tried_at < 15000)
        return;
    g_lists_tried_at = now;
    start_locked();
    g_lists.loading = true;
    g_lists.failed = false;
    g_want_lists = true;
    bump();
    g_net_cv.notify_all();
}

void search(const std::string& name, const std::string& country_code, const std::string& genre) {
    std::lock_guard<std::mutex> l(g_m);
    if (g_test)
        return;
    start_locked();
    g_search_req = SearchReq{name, country_code, genre};
    g_results.searching = true;
    g_results.failed = false;
    bump();
    g_net_cv.notify_all();
}

void play(const Station& station) {
    std::lock_guard<std::mutex> l(g_m);
    if (g_test) {
        g_player.station = station;
        g_player.status = Status::Playing;
        bump();
        return;
    }
    start_locked();
    g_cmd = Cmd::Play;
    g_cmd_station = station;
    g_player_cv.notify_all();
}

void stop() {
    std::lock_guard<std::mutex> l(g_m);
    if (g_test) {
        g_player.status = Status::Stopped;
        bump();
        return;
    }
    if (!g_started)
        return;
    g_cmd = Cmd::Stop;
    g_player_cv.notify_all();
}

void set_volume(int percent) {
    percent = std::clamp(percent, 0, 100);
    std::lock_guard<std::mutex> l(g_m);
    if (percent == g_volume)
        return;
    g_volume = percent;
    g_volume_dirty = true;
    g_player_cv.notify_all();
}

uint32_t revision() { return g_rev.load(std::memory_order_acquire); }

Lists lists() {
    std::lock_guard<std::mutex> l(g_m);
    return g_lists;
}

Results results() {
    std::lock_guard<std::mutex> l(g_m);
    return g_results;
}

Player player() {
    std::lock_guard<std::mutex> l(g_m);
    return g_player;
}

std::vector<Station> favorites() {
    std::lock_guard<std::mutex> l(g_m);
    load_favorites_locked();
    return g_favorites;
}

bool is_favorite(const std::string& uuid) {
    std::lock_guard<std::mutex> l(g_m);
    load_favorites_locked();
    return std::any_of(g_favorites.begin(), g_favorites.end(), [&](const Station& s) { return s.uuid == uuid; });
}

void toggle_favorite(const Station& station) {
    if (station.uuid.empty())
        return;
    std::lock_guard<std::mutex> l(g_m);
    load_favorites_locked();
    const auto it = std::find_if(g_favorites.begin(), g_favorites.end(), [&](const Station& s) { return s.uuid == station.uuid; });
    if (it != g_favorites.end())
        g_favorites.erase(it);
    else
        g_favorites.push_back(station);
    save_favorites_locked();
    bump();
}

void shutdown() {
    {
        std::lock_guard<std::mutex> l(g_m);
        g_stop = true;
    }
    {
        std::lock_guard<std::mutex> l(g_req_m); // a directory request or a title probe under way ends now
        if (g_active) {
            WinHttpCloseHandle(g_active);
            g_active = nullptr;
        }
    }
    g_net_cv.notify_all();
    g_player_cv.notify_all();
    if (g_net.joinable())
        g_net.join();
    if (g_player_thread.joinable())
        g_player_thread.join();
}

void set_for_tests(const Lists& lists, const Results& results, const Player& player) {
    std::lock_guard<std::mutex> l(g_m);
    g_test = true;
    g_lists = lists;
    g_results = results;
    g_player = player;
    bump();
}

void set_folder(const std::string& folder) {
    std::lock_guard<std::mutex> l(g_m);
    g_folder = folder;
    g_favorites.clear();
    g_favorites_loaded = false;
}

} // namespace ui::radio
