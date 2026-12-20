#include "discord.hpp"

#include "../core/log.hpp"

#include <Windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

namespace ui::discord {
namespace {

constexpr uint32_t kOpHandshake = 0, kOpFrame = 1, kOpClose = 2, kOpPing = 3, kOpPong = 4;
constexpr unsigned long long kMinSendGapMs = 5000; // Discord allows 5 activity updates in 20 s
constexpr unsigned long long kRetryMs = 15000;     // after "not running" or a refusal
constexpr uint32_t kMaxFrame = 64 * 1024;

std::mutex g_m;
std::condition_variable g_cv;
std::thread g_thread;
bool g_stop = false;
Presence g_want;
bool g_enabled = false;
std::string g_status = "off";
std::wstring g_base = L"\\\\.\\pipe\\discord-ipc-";
unsigned g_poll_ms = 500;

void set_status(const std::string& s) {
    std::lock_guard<std::mutex> l(g_m);
    if (g_status != s)
        LOGI("discord: %s", s.c_str());
    g_status = s;
}

bool write_all(HANDLE pipe, const std::vector<uint8_t>& bytes) {
    DWORD written = 0;
    return WriteFile(pipe, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size();
}

// Waits (up to `timeout_ms`) until `need` bytes can be read without blocking. False on a broken pipe or the timeout.
bool wait_bytes(HANDLE pipe, DWORD need, unsigned timeout_ms) {
    const ULONGLONG until = GetTickCount64() + timeout_ms;
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr))
            return false;
        if (avail >= need)
            return true;
        if (GetTickCount64() >= until)
            return false;
        Sleep(10);
    }
}

// One frame, waiting at most `timeout_ms` for it to start (0: only when one is there already).
bool read_frame(HANDLE pipe, unsigned timeout_ms, uint32_t& op, std::string& json) {
    if (!wait_bytes(pipe, 8, timeout_ms))
        return false;
    uint32_t head[2] = {};
    DWORD got = 0;
    if (!ReadFile(pipe, head, 8, &got, nullptr) || got != 8)
        return false;
    op = head[0];
    if (head[1] > kMaxFrame || !wait_bytes(pipe, head[1], 2000))
        return false;
    json.assign(head[1], '\0');
    if (head[1] > 0 && (!ReadFile(pipe, json.data(), head[1], &got, nullptr) || got != head[1]))
        return false;
    return true;
}

// The value of "key":"..." in a reply (good enough for Discord's flat messages).
std::string field(const std::string& json, const char* key) {
    const std::string k = std::string("\"") + key + "\":\"";
    const size_t at = json.find(k);
    if (at == std::string::npos)
        return {};
    const size_t from = at + k.size();
    const size_t to = json.find('"', from);
    return to == std::string::npos ? std::string() : json.substr(from, to - from);
}

HANDLE connect(const std::string& app_id) {
    for (int i = 0; i < 10; ++i) {
        const std::wstring name = g_base + std::to_wstring(i);
        HANDLE pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE)
            continue;
        uint32_t op = 0;
        std::string reply;
        if (!write_all(pipe, frame(kOpHandshake, "{\"v\":1,\"client_id\":\"" + json_escape(app_id) + "\"}")) || !read_frame(pipe, 3000, op, reply)) {
            CloseHandle(pipe);
            continue;
        }
        if (op == kOpFrame && reply.find("\"READY\"") != std::string::npos) {
            set_status("connected");
            return pipe;
        }
        const std::string msg = field(reply, "message");
        set_status("Discord: " + (msg.empty() ? std::string("refused the connection") : msg));
        CloseHandle(pipe);
        return INVALID_HANDLE_VALUE; // a refusal (a wrong application id): not worth the other pipes
    }
    set_status("Discord is not running");
    return INVALID_HANDLE_VALUE;
}

// Reads whatever Discord sent (replies, pings). False when it closed the connection.
bool drain(HANDLE pipe) {
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr))
            return false;
        if (avail < 8)
            return true;
        uint32_t op = 0;
        std::string json;
        if (!read_frame(pipe, 0, op, json))
            return false;
        if (op == kOpClose)
            return false;
        if (op == kOpPing && !write_all(pipe, frame(kOpPong, json)))
            return false;
        if (op == kOpFrame && json.find("\"evt\":\"ERROR\"") != std::string::npos)
            set_status("Discord: " + field(json, "message"));
    }
}

void helper_main() {
    SetThreadDescription(GetCurrentThread(), L"doliprane discord");
    HANDLE pipe = INVALID_HANDLE_VALUE;
    std::string pipe_app;
    std::string sent;
    unsigned long long sent_at = 0, retry_at = 0;
    int nonce = 1;
    const unsigned long pid = GetCurrentProcessId();
    const auto close_pipe = [&](bool clear) {
        if (pipe == INVALID_HANDLE_VALUE)
            return;
        if (clear)
            write_all(pipe, frame(kOpFrame, activity_json(nullptr, pid, nonce++)));
        CloseHandle(pipe);
        pipe = INVALID_HANDLE_VALUE;
        sent.clear();
    };
    for (;;) {
        Presence want;
        bool enabled = false;
        {
            std::unique_lock<std::mutex> l(g_m);
            g_cv.wait_for(l, std::chrono::milliseconds(g_poll_ms), [] { return g_stop; });
            if (g_stop)
                break;
            want = g_want;
            enabled = g_enabled && !want.app_id.empty();
        }
        const unsigned long long now = GetTickCount64();
        if (!enabled) {
            close_pipe(true);
            set_status("off");
            continue;
        }
        if (pipe != INVALID_HANDLE_VALUE && pipe_app != want.app_id)
            close_pipe(true); // another application: start over
        if (pipe == INVALID_HANDLE_VALUE) {
            if (now < retry_at && pipe_app == want.app_id)
                continue;
            pipe_app = want.app_id;
            pipe = connect(want.app_id);
            if (pipe == INVALID_HANDLE_VALUE) {
                retry_at = now + kRetryMs;
                continue;
            }
            sent_at = 0;
        }
        if (!drain(pipe)) {
            close_pipe(false);
            set_status("Discord closed the connection");
            retry_at = now + kRetryMs;
            continue;
        }
        const std::string json = activity_json(&want, pid, 0);
        if (json != sent && now - sent_at >= kMinSendGapMs) {
            if (!write_all(pipe, frame(kOpFrame, activity_json(&want, pid, nonce++)))) {
                close_pipe(false);
                set_status("Discord closed the connection");
                retry_at = now + kRetryMs;
                continue;
            }
            sent = json;
            sent_at = now;
        }
    }
    close_pipe(true);
}

void put(std::string& out, const char* key, const std::string& value, bool& first) {
    if (value.size() < 2) // Discord refuses texts shorter than 2 characters
        return;
    std::string v = value.substr(0, 128);
    while (!v.empty() && (static_cast<unsigned char>(v.back()) & 0xC0) == 0x80) // never cut a UTF-8 letter in half
        v.pop_back();
    if (!v.empty() && static_cast<unsigned char>(v.back()) >= 0xC0)
        v.pop_back();
    out += first ? "" : ",";
    out += "\"";
    out += key;
    out += "\":\"" + json_escape(v) + "\"";
    first = false;
}

} // namespace

std::string expand(const std::string& text, bool in_match, int speed, const std::string& name) {
    std::string out;
    for (size_t i = 0; i < text.size();) {
        const auto take = [&](const char* tag, const std::string& with) {
            const size_t n = std::strlen(tag);
            if (text.compare(i, n, tag) != 0)
                return false;
            out += with;
            i += n;
            return true;
        };
        if (take("{status}", in_match ? "In a match" : "In the main menu") || take("{speed}", in_match ? std::to_string(speed) + " u/s" : std::string()) ||
            take("{name}", name))
            continue;
        out += text[i++];
    }
    // what is left around an empty placeholder
    while (!out.empty() && (out.back() == ' ' || out.back() == '-' || out.back() == '|'))
        out.pop_back();
    return out;
}

std::string json_escape(const std::string& s) {
    std::string out;
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += ch;
        } else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", c);
            out += buf;
        } else {
            out += ch;
        }
    }
    return out;
}

std::string activity_json(const Presence* p, unsigned long pid, int nonce) {
    std::string out = "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(pid);
    if (p) {
        out += ",\"activity\":{";
        bool first = true;
        put(out, "details", p->details, first);
        put(out, "state", p->state, first);
        if (p->start > 0) {
            out += first ? "" : ",";
            out += "\"timestamps\":{\"start\":" + std::to_string(p->start) + "}";
            first = false;
        }
        std::string assets;
        bool afirst = true;
        put(assets, "large_image", p->large_image, afirst);
        put(assets, "large_text", p->large_text, afirst);
        put(assets, "small_image", p->small_image, afirst);
        put(assets, "small_text", p->small_text, afirst);
        if (!assets.empty()) {
            out += first ? "" : ",";
            out += "\"assets\":{" + assets + "}";
        }
        out += "}";
    }
    out += "},\"nonce\":\"" + std::to_string(nonce) + "\"}";
    return out;
}

std::vector<uint8_t> frame(uint32_t opcode, const std::string& json) {
    std::vector<uint8_t> out(8 + json.size());
    const uint32_t len = static_cast<uint32_t>(json.size());
    std::memcpy(out.data(), &opcode, 4);
    std::memcpy(out.data() + 4, &len, 4);
    std::memcpy(out.data() + 8, json.data(), json.size());
    return out;
}

void set(const Presence& p, bool enabled) {
    {
        std::lock_guard<std::mutex> l(g_m);
        g_want = p;
        g_enabled = enabled;
        if (!enabled && !g_thread.joinable())
            return; // never started: nothing to clear
        if (!g_thread.joinable()) {
            g_stop = false;
            g_thread = std::thread(helper_main);
        }
    }
    g_cv.notify_one();
}

void shutdown() {
    {
        std::lock_guard<std::mutex> l(g_m);
        g_stop = true;
    }
    g_cv.notify_all();
    if (g_thread.joinable())
        g_thread.join();
    std::lock_guard<std::mutex> l(g_m);
    g_status = "off";
}

std::string status() {
    std::lock_guard<std::mutex> l(g_m);
    return g_status;
}

void set_pipe_base_for_tests(const std::wstring& base, unsigned poll_ms) {
    std::lock_guard<std::mutex> l(g_m);
    g_base = base;
    g_poll_ms = poll_ms;
}

} // namespace ui::discord
