#pragma once
// The radio (hud tab, "radio" page): stations from the radio-browser.info directory (worldwide, community run, no account or key),
// searched by name, country and genre, played with Windows' own media player (WinRT MediaPlayer: MP3, AAC and HLS streams). The
// directory's answers, opening a stream and reading what it is playing all happen on helper threads; the menu never waits: it reads
// snapshots (when revision() moved) and queues requests. Favourites are kept in C:\doliprane_cs2\radio_favorites.txt.
#include <cstdint>
#include <string>
#include <vector>

namespace ui::radio {

struct Station {
    std::string uuid, name, url, country, countrycode, tags, codec; // UTF-8
    int bitrate = 0;                                                 // kbps, 0 = unknown
    bool hls = false;
};

// A country or a genre in the filter lists.
struct Choice {
    std::string name; // shown: "France", "jazz"
    std::string key;  // what a search sends: "FR", "jazz"
    int stations = 0;
};

struct Lists {
    bool loading = false, ready = false, failed = false;
    std::vector<Choice> countries; // by name
    std::vector<Choice> genres;    // most stations first
};

struct Results {
    bool searching = false, failed = false;
    std::vector<Station> stations; // most listened first
};

enum class Status { Stopped, Connecting, Playing, Failed };

struct Player {
    Status status = Status::Stopped;
    Station station;   // what plays (or played last)
    std::string title; // what the station says it plays now ("" = it does not say)
};

// The countries and genres (once; asked again after a failure, it tries again).
void request_lists();
// A new search; the newest one wins. Empty fields are left out of it (all of them empty: the most listened stations worldwide).
void search(const std::string& name, const std::string& country_code, const std::string& genre);
void play(const Station& station);
void stop();
void set_volume(int percent); // 0 ... 100

// Counts up whenever the lists, the results, the player or the favourites changed.
[[nodiscard]] uint32_t revision();
[[nodiscard]] Lists lists();
[[nodiscard]] Results results();
[[nodiscard]] Player player();

[[nodiscard]] std::vector<Station> favorites();
[[nodiscard]] bool is_favorite(const std::string& uuid);
void toggle_favorite(const Station& station);

// Stops the stream and the helper threads (before the DLL unloads).
void shutdown();

// Tests / the preview tool: fixed data instead of the directory and the player (no helper thread, no network); `folder` for the
// favourites file.
void set_for_tests(const Lists& lists, const Results& results, const Player& player);
void set_folder(const std::string& folder);

// The URL-encoding a search uses (UTF-8, RFC 3986 unreserved characters kept). Tested.
[[nodiscard]] std::string url_encode(const std::string& s);
// The directory's JSON answers, read into what the menu shows. False when the text is not the expected JSON. Tested.
bool parse_stations(const std::string& json, std::vector<Station>& out);
bool parse_choices(const std::string& json, bool countries, std::vector<Choice>& out);
// "StreamTitle='Artist - Song';StreamUrl='';" -> "Artist - Song". Tested.
[[nodiscard]] std::string stream_title(const std::string& icy_metadata);

} // namespace ui::radio
