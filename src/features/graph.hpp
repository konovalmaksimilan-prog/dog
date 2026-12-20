#pragma once
#include <vector>

namespace feat {

// One command tick of the local player, recorded for the velocity graph.
struct GraphSample {
    float speed = 0.f;      // horizontal speed
    float vz = 0.f;         // vertical speed
    bool ground = false;    // on the ground at the start of the tick
};

constexpr int kGraphCapacity = 64 * 30; // 30 s of 64 Hz ticks

// Written from the command hook, read from the render thread.
void graph_push(const GraphSample& s);
// Copies the newest `count` samples (oldest first) into `out`; returns how many there were.
int graph_copy(std::vector<GraphSample>& out, int count);
void graph_clear();

} // namespace feat
