// The radio's offline checks: the directory's JSON, the search's URL-encoding, stream titles, the favourites file, the panorama scripts.
// "--live" also runs the real thing once: the directory (radio-browser.info) and a station played at volume 0 for a few seconds.
#include "core/log.hpp"
#include "ui/radio.hpp"
#include "ui/radio_button.hpp"

#include <Windows.h>

#include <cstdio>
#include <cstring>
#include <string>

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                                                    \
    do {                                                                    \
        if (cond) {                                                         \
            ++g_pass;                                                       \
        } else {                                                            \
            ++g_fail;                                                       \
            std::printf("  FAIL %s:%d  %s\n    ", __FILE__, __LINE__, #cond); \
            std::printf(__VA_ARGS__);                                       \
            std::printf("\n");                                              \
        }                                                                   \
    } while (0)

namespace ui {
// the radio button's config is read through cfg::get(); this test links no config, so the button module is only checked for its scripts
}

static void test_parsing() {
    std::printf("[directory answers]\n");
    using namespace ui::radio;
    const std::string stations = R"([
      {"stationuuid":"a1","name":"  Jazz Radio Blues \n","url":"http://x/old.pls","url_resolved":"http://jazzblues.example/high.mp3","country":"France",
       "countrycode":"FR","tags":"blues,jazz","codec":"MP3","bitrate":128,"hls":0},
      {"stationuuid":"b2","name":"FIP","url":"https://fip.example/fip.m3u8","url_resolved":"","country":"France","countrycode":"FR","tags":"",
       "codec":"AAC","bitrate":null,"hls":1},
      {"stationuuid":"c3","name":"No stream","url":"","url_resolved":"","country":"X"},
      {"stationuuid":"","name":"No id","url_resolved":"http://y/z.mp3"},
      "garbage", 42
    ])";
    std::vector<Station> out;
    CHECK(parse_stations(stations, out), "the stations parse");
    CHECK(out.size() == 2, "the playable ones are kept (%zu)", out.size());
    if (out.size() == 2) {
        CHECK(out[0].name == "Jazz Radio Blues" && out[0].url == "http://jazzblues.example/high.mp3" && out[0].bitrate == 128 && !out[0].hls &&
                  out[0].countrycode == "FR" && out[0].tags == "blues,jazz",
              "fields, the name trimmed, the resolved url preferred");
        CHECK(out[1].url == "https://fip.example/fip.m3u8" && out[1].hls && out[1].bitrate == 0, "no resolved url: the plain one; hls; a null bitrate is 0");
    }
    CHECK(!parse_stations("not json", out) && !parse_stations("{\"a\":1}", out), "not a JSON list: refused");

    std::vector<Choice> c;
    CHECK(parse_choices(R"([{"name":"France","iso_3166_1":"FR","stationcount":3695},{"name":"Nowhere","iso_3166_1":"","stationcount":3},
                            {"name":"Empty","iso_3166_1":"EM","stationcount":0}])",
                        true, c) &&
              c.size() == 1 && c[0].key == "FR" && c[0].stations == 3695,
          "countries: name, code, count; no code or no station: left out");
    CHECK(parse_choices(R"([{"name":"jazz","stationcount":1500},{"name":"рок","stationcount":900},{"name":"x","stationcount":50},
                            {"name":"a very long tag that nobody would ever pick","stationcount":40},{"name":"80s","stationcount":700}])",
                        false, c) &&
              c.size() == 2 && c[0].key == "jazz" && c[1].name == "80s",
          "genres: plain short tags only (%zu)", c.size());
}

static void test_text() {
    std::printf("[url encoding and stream titles]\n");
    using namespace ui::radio;
    CHECK(url_encode("jazz") == "jazz" && url_encode("hip hop") == "hip%20hop" && url_encode("r&b/soul") == "r%26b%2Fsoul", "spaces and symbols");
    CHECK(url_encode("caf\xC3\xA9") == "caf%C3%A9" && url_encode("a-b_c.d~e") == "a-b_c.d~e", "UTF-8 bytes; unreserved characters kept");
    CHECK(stream_title("StreamTitle='Miles Davis - So What';StreamUrl='';") == "Miles Davis - So What", "a title");
    CHECK(stream_title("StreamTitle='';") == "" && stream_title("nothing here") == "", "no title");
    CHECK(stream_title(std::string("StreamTitle='Daft Punk - One More Time';\0\0\0", 46)) == "Daft Punk - One More Time", "padded with zeros");
    CHECK(stream_title("StreamTitle='It's Alright';") == "It's Alright", "an apostrophe inside the title");
}

static void test_favorites() {
    std::printf("[favourites]\n");
    using namespace ui::radio;
    CreateDirectoryA("bin\\tests", nullptr);
    CreateDirectoryA("bin\\tests\\radio", nullptr);
    DeleteFileA("bin\\tests\\radio\\radio_favorites.txt");
    set_folder("bin\\tests\\radio");
    CHECK(favorites().empty(), "none at first");
    Station a;
    a.uuid = "a1";
    a.name = "Jazz\tRadio";
    a.url = "http://jazz.example/high.mp3";
    a.country = "France";
    a.countrycode = "FR";
    a.codec = "MP3";
    a.bitrate = 128;
    a.tags = "blues,jazz";
    Station b = a;
    b.uuid = "b2";
    b.name = "FIP";
    b.hls = true;
    toggle_favorite(a);
    toggle_favorite(b);
    CHECK(is_favorite("a1") && is_favorite("b2") && favorites().size() == 2, "two favourites");
    set_folder("bin\\tests\\radio"); // read back from the file
    const auto f = favorites();
    CHECK(f.size() == 2 && f[0].name == "Jazz Radio" && f[0].bitrate == 128 && f[0].tags == "blues,jazz" && f[1].hls && f[1].url == a.url,
          "read back from the file (a tab in a name becomes a space)");
    toggle_favorite(a);
    CHECK(!is_favorite("a1") && is_favorite("b2"), "the second toggle takes it out");
}

static void test_scripts() {
    std::printf("[the button's panorama scripts]\n");
    using namespace ui::radio_button;
    const std::string in = kInsertScript;
    CHECK(in.find("FindChildTraverse('MainMenuNavBarQuit')") != std::string::npos && in.find("MoveChildBefore(b,quit)") != std::string::npos,
          "it goes just before the quit button");
    CHECK(in.find("'DolipraneRadioButton'") != std::string::npos && in.find("'DolipraneRadioClicked'") != std::string::npos &&
              in.find("rush_radio_win.vsvg") != std::string::npos && in.find("mainmenu-top-navbar__radio-iconbtn") != std::string::npos,
          "its id, the click marker, the radio tower icon, the top bar's button style");
    CHECK(in.find("if(b&&b.IsValid())return;") != std::string::npos, "never put in twice");
    CHECK(std::string(kRemoveScript).find("'DolipraneRadioButton'") != std::string::npos &&
              std::string(kClearClickScript).find("'DolipraneRadioClicked'") != std::string::npos,
          "the remove and clear scripts look for the same ids");
    int depth = 0;
    bool balanced = true;
    for (const char ch : in) {
        depth += ch == '(' ? 1 : (ch == ')' ? -1 : 0);
        balanced &= depth >= 0;
    }
    CHECK(balanced && depth == 0, "its parentheses balance");
}

static void test_fake_player() {
    std::printf("[the player, as the menu sees it]\n");
    using namespace ui::radio;
    Lists l;
    l.ready = true;
    l.countries = {{"France", "FR", 3695}};
    Results r;
    Station s;
    s.uuid = "a1";
    s.name = "Jazz Radio";
    s.url = "http://jazz.example/high.mp3";
    r.stations = {s};
    set_for_tests(l, r, Player{});
    const uint32_t rev = revision();
    play(s);
    CHECK(player().status == Status::Playing && player().station.uuid == "a1" && revision() != rev, "play: playing, and the menu sees a change");
    stop();
    CHECK(player().status == Status::Stopped, "stop");
    request_lists();
    search("x", "FR", "jazz");
    CHECK(lists().countries.size() == 1 && results().stations.size() == 1, "test data: no network asked for");
}

// The real directory and Windows' player, once (volume 0: nothing is heard).
static int live() {
    using namespace ui::radio;
    std::printf("[live: radio-browser.info and Windows' player]\n");
    set_volume(0);
    request_lists();
    search("", "FR", "jazz");
    const ULONGLONG t0 = GetTickCount64();
    while (GetTickCount64() - t0 < 30000 && (lists().loading || results().searching))
        Sleep(100);
    const Lists l = lists();
    const Results r = results();
    std::printf("  lists: %s, %zu countries, %zu genres (first: %s)\n", l.ready ? "ready" : (l.failed ? "FAILED" : "?"), l.countries.size(),
                l.genres.size(), l.genres.empty() ? "-" : l.genres[0].name.c_str());
    std::printf("  search FR / jazz: %s, %zu stations\n", r.failed ? "FAILED" : "ok", r.stations.size());
    CHECK(l.ready && l.countries.size() > 100 && l.genres.size() > 50, "the lists came");
    CHECK(!r.failed && !r.stations.empty(), "the search found stations");
    if (r.stations.empty())
        return 1;
    for (size_t i = 0; i < r.stations.size() && i < 3; ++i)
        std::printf("    %s  (%s %d kbps)  %s\n", r.stations[i].name.c_str(), r.stations[i].codec.c_str(), r.stations[i].bitrate, r.stations[i].url.c_str());
    play(r.stations[0]);
    const ULONGLONG t1 = GetTickCount64();
    Status last = Status::Stopped;
    while (GetTickCount64() - t1 < 30000) {
        const Player p = player();
        if (p.status != last) {
            last = p.status;
            std::printf("  %.1fs: %s\n", (GetTickCount64() - t1) / 1000.0,
                        last == Status::Connecting ? "connecting" : last == Status::Playing ? "playing" : last == Status::Failed ? "FAILED" : "stopped");
        }
        if (!p.title.empty()) {
            std::printf("  now playing: %s\n", p.title.c_str());
            break;
        }
        if (last == Status::Failed)
            break;
        Sleep(200);
    }
    CHECK(player().status == Status::Playing, "the station plays");
    stop();
    Sleep(500);
    shutdown();
    std::printf("  shut down\n");
    return 0;
}

int main(int argc, char** argv) {
    logger::init("bin\\tests\\radio_tests_log.txt");
    if (argc > 1 && std::strcmp(argv[1], "--live") == 0) {
        live();
    } else {
        test_parsing();
        test_text();
        test_favorites();
        test_scripts();
        test_fake_player();
    }
    std::printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
    logger::shutdown();
    return g_fail ? 1 : 0;
}
