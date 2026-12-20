#include "graph.hpp"

#include <mutex>

namespace feat {
namespace {

std::mutex g_lock;
GraphSample g_ring[kGraphCapacity];
int g_head = 0;  // next slot to write
int g_count = 0; // valid samples

} // namespace

void graph_push(const GraphSample& s) {
    std::lock_guard<std::mutex> l(g_lock);
    g_ring[g_head] = s;
    g_head = (g_head + 1) % kGraphCapacity;
    if (g_count < kGraphCapacity)
        ++g_count;
}

int graph_copy(std::vector<GraphSample>& out, int count) {
    std::lock_guard<std::mutex> l(g_lock);
    if (count > g_count)
        count = g_count;
    if (count < 0)
        count = 0;
    out.resize(static_cast<size_t>(count));
    int idx = (g_head - count + kGraphCapacity) % kGraphCapacity;
    for (int i = 0; i < count; ++i) {
        out[static_cast<size_t>(i)] = g_ring[idx];
        idx = (idx + 1) % kGraphCapacity;
    }
    return count;
}

void graph_clear() {
    std::lock_guard<std::mutex> l(g_lock);
    g_head = g_count = 0;
}

} // namespace feat
