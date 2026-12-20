#pragma once
// Freeze finder: the game's threads say when they enter our code and which step they are on; the loader's loop (main.cpp, every
// 100 ms) logs a thread that has been inside one of our steps for more than two seconds, and again when it comes back. A frozen game
// then leaves the step it froze in at the end of log.txt.
namespace watchdog {

enum Thread { kRender = 0, kMain, kThreads };

// A frame / tick of ours begins on that thread (at `stage`, a string literal), moves on to another step, ends.
void begin(Thread t, const char* stage);
void stage(Thread t, const char* stage);
void end(Thread t);

// The loader's loop: logs what is stuck (and what came back). `now_ms` is GetTickCount64.
void check(unsigned long long now_ms);

// Tests: the thresholds the check uses, and what it last logged ("" = nothing).
constexpr unsigned long long kStuckMs = 2000;
const char* last_report_for_tests();

// Scope form: begin on entry, end on exit.
struct Frame {
    Thread t;
    Frame(Thread thread, const char* first) : t(thread) { begin(t, first); }
    ~Frame() { end(t); }
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
};

} // namespace watchdog
