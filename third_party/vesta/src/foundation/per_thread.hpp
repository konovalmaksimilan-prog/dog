#pragma once
// doliprane port: `thread_local` without the loader's TLS. doliprane is mapped into the game by hand, with no TLS directory, so a
// `thread_local` variable would read whatever the thread's slot of another module holds. A per_thread<T> keeps one T per thread in a
// fiber-local slot (FlsAlloc: dynamic, works in any module) and deletes it when the thread ends. It is constant-initialised (no
// dynamic initialisation to race, the project builds with /Zc:threadSafeInit-); the slot is taken on first use. Every slot taken is
// written down: release_per_thread_slots() frees them all when doliprane unloads (a slot's callback left behind would run, on the next
// thread to end, inside a module that is gone).
#include <windows.h>

#include <algorithm>
#include <atomic>

namespace foundation
{

namespace detail
{
inline constexpr int k_max_slots = 64;
inline std::atomic<DWORD> g_slots[k_max_slots]{};
inline std::atomic<int> g_slot_count{0};
inline void remember_slot(DWORD slot) noexcept
{
    const int at = g_slot_count.fetch_add(1, std::memory_order_acq_rel);
    if (at < k_max_slots)
        g_slots[at].store(slot + 1, std::memory_order_release); // 0 = empty
}
} // namespace detail

// Frees every slot taken (each thread's value is deleted by its callback). After the workers using them have stopped.
inline void release_per_thread_slots() noexcept
{
    const int n = (std::min)(detail::g_slot_count.load(std::memory_order_acquire), detail::k_max_slots);
    for (int i = 0; i < n; ++i)
        if (const DWORD stored = detail::g_slots[i].exchange(0, std::memory_order_acq_rel))
            ::FlsFree(stored - 1);
    detail::g_slot_count.store(0, std::memory_order_release);
}

template<typename T>
class per_thread
{
public:
    constexpr per_thread() noexcept = default;
    per_thread(const per_thread&) = delete;
    per_thread& operator=(const per_thread&) = delete;

    [[nodiscard]] T& get()
    {
        const DWORD slot = index();
        if (slot == FLS_OUT_OF_INDEXES)
            return fallback(); // no slot left: one shared value (never seen in practice)
        auto* value = static_cast<T*>(::FlsGetValue(slot));
        if (!value)
        {
            value = new T{};
            ::FlsSetValue(slot, value);
        }
        return *value;
    }

private:
    static void WINAPI release(void* value) noexcept { delete static_cast<T*>(value); }

    [[nodiscard]] DWORD index() noexcept
    {
        DWORD slot = m_index.load(std::memory_order_acquire);
        if (slot != k_unset)
            return slot;
        const DWORD fresh = ::FlsAlloc(&release);
        DWORD expected = k_unset;
        if (!m_index.compare_exchange_strong(expected, fresh, std::memory_order_acq_rel))
        {
            if (fresh != FLS_OUT_OF_INDEXES)
                ::FlsFree(fresh); // another thread took one first
            return expected;
        }
        if (fresh != FLS_OUT_OF_INDEXES)
            detail::remember_slot(fresh);
        return fresh;
    }

    [[nodiscard]] static T& fallback()
    {
        static T shared{};
        return shared;
    }

    static constexpr DWORD k_unset = 0xFFFFFFFEu;
    std::atomic<DWORD> m_index{k_unset};
};

} // namespace foundation
