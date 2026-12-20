// The Discord rich presence against a fake Discord: a named pipe of the test's own (never the real \\.\pipe\discord-ipc-N) that speaks
// the same protocol. Checks the texts, the JSON, the handshake, an update, the clear on "off" and a refused application id.
#include "core/log.hpp"
#include "ui/discord.hpp"

#include <Windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static int g_fail = 0;
#define CHECK(cond, ...)                                                                                                                   \
    do {                                                                                                                                   \
        if (!(cond)) {                                                                                                                     \
            std::printf("  FAIL %s:%d  %s\n    ", __FILE__, __LINE__, #cond);                                                              \
            std::printf(__VA_ARGS__);                                                                                                      \
            std::printf("\n");                                                                                                             \
            ++g_fail;                                                                                                                      \
        }                                                                                                                                  \
    } while (0)

static const wchar_t* kBase = L"\\\\.\\pipe\\doliprane-test-discord-ipc-";

struct FakeDiscord {
    std::mutex m;
    std::vector<std::string> got; // every JSON received, in order
    std::string handshake;
    bool refuse = false;
    std::atomic<bool> stop{false};
    std::thread t;

    static bool read_exact(HANDLE h, void* p, DWORD n) {
        DWORD got = 0, total = 0;
        while (total < n) {
            if (!ReadFile(h, static_cast<char*>(p) + total, n - total, &got, nullptr) || got == 0)
                return false;
            total += got;
        }
        return true;
    }
    static void send(HANDLE h, uint32_t op, const std::string& json) {
        const auto f = ui::discord::frame(op, json);
        DWORD w = 0;
        WriteFile(h, f.data(), static_cast<DWORD>(f.size()), &w, nullptr);
    }

    void run() {
        while (!stop) {
            HANDLE h = CreateNamedPipeW((std::wstring(kBase) + L"0").c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0,
                                        nullptr);
            if (h == INVALID_HANDLE_VALUE)
                return;
            if (!ConnectNamedPipe(h, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) {
                CloseHandle(h);
                continue;
            }
            if (stop) {
                CloseHandle(h);
                return;
            }
            uint32_t head[2];
            if (read_exact(h, head, 8)) {
                std::string json(head[1], '\0');
                read_exact(h, json.data(), head[1]);
                {
                    std::lock_guard<std::mutex> l(m);
                    handshake = json;
                }
                if (refuse) {
                    send(h, 2, "{\"code\":4000,\"message\":\"Invalid Client ID\"}");
                } else {
                    send(h, 1, "{\"cmd\":\"DISPATCH\",\"data\":{\"v\":1},\"evt\":\"READY\",\"nonce\":null}");
                    while (read_exact(h, head, 8)) {
                        std::string body(head[1], '\0');
                        if (!read_exact(h, body.data(), head[1]))
                            break;
                        {
                            std::lock_guard<std::mutex> l(m);
                            got.push_back(body);
                        }
                        send(h, 1, "{\"cmd\":\"SET_ACTIVITY\",\"data\":{},\"evt\":null,\"nonce\":\"1\"}");
                    }
                }
            }
            FlushFileBuffers(h);
            DisconnectNamedPipe(h);
            CloseHandle(h);
        }
    }
    size_t count() {
        std::lock_guard<std::mutex> l(m);
        return got.size();
    }
    std::string last() {
        std::lock_guard<std::mutex> l(m);
        return got.empty() ? std::string() : got.back();
    }
};

static bool wait_for(const std::function<bool()>& ok, unsigned ms) {
    const ULONGLONG until = GetTickCount64() + ms;
    while (GetTickCount64() < until) {
        if (ok())
            return true;
        Sleep(20);
    }
    return ok();
}

int main(int argc, char** argv) {
    logger::init(argc > 1 ? argv[1] : "discord_tests_log.txt");
    using namespace ui::discord;
    std::printf("[discord rich presence]\n");

    // ---- texts
    CHECK(expand("{status}", true, 312, "me") == "In a match", "status in a match");
    CHECK(expand("{status}", false, 0, "me") == "In the main menu", "status in the main menu");
    CHECK(expand("{name} - {speed}", true, 312, "byte") == "byte - 312 u/s", "%s", expand("{name} - {speed}", true, 312, "byte").c_str());
    CHECK(expand("{name} - {speed}", false, 312, "byte") == "byte", "an empty placeholder takes its separator with it: %s", expand("{name} - {speed}", false, 312, "byte").c_str());
    CHECK(json_escape("a\"b\\c\nd") == "a\\\"b\\\\c\\u000ad", "%s", json_escape("a\"b\\c\nd").c_str());
    CHECK(json_escape("caf\xc3\xa9") == "caf\xc3\xa9", "UTF-8 is kept");

    Presence p;
    p.app_id = "123456789012345678";
    p.details = "doliprane";
    p.state = "x"; // too short: left out
    p.start = 1760000000;
    p.large_image = "logo";
    const std::string j = activity_json(&p, 42, 7);
    CHECK(j == "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":42,\"activity\":{\"details\":\"doliprane\",\"timestamps\":{\"start\":1760000000},\"assets\":{\"large_image\":\"logo\"}}},\"nonce\":\"7\"}",
          "%s", j.c_str());
    CHECK(activity_json(nullptr, 42, 8) == "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":42},\"nonce\":\"8\"}", "clearing: no activity");
    std::string longer(200, 'a');
    p.details = longer;
    CHECK(activity_json(&p, 1, 1).find(std::string(129, 'a')) == std::string::npos && activity_json(&p, 1, 1).find(std::string(128, 'a')) != std::string::npos,
          "texts are cut to 128 characters");
    const auto f = frame(1, "{}");
    CHECK(f.size() == 10 && f[0] == 1 && f[4] == 2 && f[8] == '{', "frame header");

    // ---- against the fake Discord
    set_pipe_base_for_tests(kBase, 50);
    {
        FakeDiscord fake;
        fake.t = std::thread([&] { fake.run(); });
        Sleep(100);
        p.details = "doliprane";
        p.state = "In a match";
        set(p, true);
        CHECK(wait_for([&] { return fake.count() >= 1; }, 3000), "an activity arrived");
        {
            std::lock_guard<std::mutex> l(fake.m);
            CHECK(fake.handshake == "{\"v\":1,\"client_id\":\"123456789012345678\"}", "handshake: %s", fake.handshake.c_str());
        }
        CHECK(fake.last().find("\"details\":\"doliprane\"") != std::string::npos && fake.last().find("\"state\":\"In a match\"") != std::string::npos, "%s",
              fake.last().c_str());
        CHECK(status() == "connected", "status: %s", status().c_str());
        // the same presence again: nothing new is sent
        Sleep(300);
        CHECK(fake.count() == 1, "an unchanged presence is not sent again (%zu)", fake.count());
        // switched off: cleared
        set(p, false);
        CHECK(wait_for([&] { return fake.count() >= 2; }, 3000) && fake.last().find("\"activity\"") == std::string::npos, "switched off: cleared (%s)", fake.last().c_str());
        CHECK(wait_for([&] { return status() == "off"; }, 2000), "status off: %s", status().c_str());
        fake.stop = true;
        shutdown();
        // wake the server's ConnectNamedPipe so it can see `stop`
        HANDLE h = CreateFileW((std::wstring(kBase) + L"0").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
        fake.t.join();
    }
    {
        // a refused application id: the status says what Discord said
        FakeDiscord fake;
        fake.refuse = true;
        fake.t = std::thread([&] { fake.run(); });
        Sleep(100);
        p.app_id = "1";
        set(p, true);
        CHECK(wait_for([&] { return status() == "Discord: Invalid Client ID"; }, 3000), "refused: %s", status().c_str());
        fake.stop = true;
        shutdown();
        HANDLE h = CreateFileW((std::wstring(kBase) + L"0").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
        fake.t.join();
    }
    {
        // nobody there
        set_pipe_base_for_tests(L"\\\\.\\pipe\\doliprane-test-nobody-", 50);
        set(p, true);
        CHECK(wait_for([&] { return status() == "Discord is not running"; }, 3000), "not running: %s", status().c_str());
        shutdown();
    }
    logger::shutdown();
    std::printf(g_fail ? "%d FAILED\n" : "all discord checks passed\n", g_fail);
    return g_fail ? 1 : 0;
}
