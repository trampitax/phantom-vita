// The recompiled game's computed calls and jumps (see calls.hpp).
#include "calls.hpp"

#include <cstdint>
#include <vector>

extern "C" {
extern NtrHostApi ntr_host;  // the recompiled game's (func_table.c), filled in when it was loaded
}

namespace arm9 {

namespace {

NtrHostApi g_runtime;  // the runtime's functions, for all the rest

struct Candidate {
    NtrFunc fn;
    const NtrOverlayInfo* overlay;  // null: not of an overlay
};
struct Slot {
    uint32_t target;        // 0: free (nothing is recompiled at 0)
    uint32_t first, count;  // in g_candidates, in the game's order
};
std::vector<Slot> g_slots;  // open addressing; a power of two, at most a quarter full
std::vector<Candidate> g_candidates;
std::vector<const NtrOverlayInfo*> g_interpreted;
uint32_t g_mask = 0;

inline uint32_t hash(uint32_t target) { return (target * 0x9E3779B1u) >> 12; }

inline bool resident(NtrCpu* c, const NtrOverlayInfo& ov) {
    for (uint32_t i = 0; i < ov.nprobes; i++)
        if (ntr_rd32(c, ov.probe_addr[i]) != ov.probe_val[i]) return false;
    return true;
}

// The targets called last, side by side: the table above is near a megabyte, and what a refresh calls lies all over it, so nearly
// every call waited for memory twice. Only those with one function to them.
struct Recent {
    uint32_t target;
    NtrFunc fn;
    const NtrOverlayInfo* overlay;  // null: not an overlay's
};
Recent g_recent[1024];

// RuntimeImpl::lookup. (Null too where the runtime would find none.)
inline NtrFunc lookup(NtrCpu* c, uint32_t target) {
    for (const NtrOverlayInfo* ov : g_interpreted)
        if ((target & ~1u) - ov->base < ov->size && resident(c, *ov)) return nullptr;
    Recent& r = g_recent[(target >> 2 ^ target >> 12) % 1024];
    if (r.target == target && target) return !r.overlay || resident(c, *r.overlay) ? r.fn : nullptr;
    for (uint32_t i = hash(target);; i++) {
        const Slot& s = g_slots[i & g_mask];
        if (s.target == 0) return nullptr;
        if (s.target != target) continue;
        const Candidate* k = &g_candidates[s.first];
        if (s.count == 1) r = {target, k->fn, k->overlay};
        // an overlay in memory wins over the code beneath it
        NtrFunc fixed = nullptr;
        for (uint32_t j = 0; j < s.count; j++) {
            if (!k[j].overlay) fixed = k[j].fn;
            else if (resident(c, *k[j].overlay)) return k[j].fn;
        }
        return fixed;
    }
}

void call(NtrCpu* c, uint32_t target) {
    if (const NtrFunc fn = lookup(c, target)) return fn(c);
    g_runtime.call(c, target);
}

void jump(NtrCpu* c, uint32_t target, uint32_t from, uint32_t entry_lr) {
    if (const NtrFunc fn = lookup(c, target)) return fn(c);
    g_runtime.jump(c, target, from, entry_lr);
}

}  // namespace

void install(const ntr::GameCode& code) {
    std::vector<const NtrOverlayInfo*> by_id;
    for (size_t i = 0; i < code.overlay_count; i++) {
        const NtrOverlayInfo& ov = code.overlays[i];
        if (ov.id >= by_id.size()) by_id.resize(ov.id + 1, nullptr);
        by_id[ov.id] = &ov;
        if (ov.flags & NTR_OVERLAY_INTERPRET) g_interpreted.push_back(&ov);
    }
    uint32_t size = 1;
    while (size < code.function_count * 4) size *= 2;
    g_mask = size - 1;
    g_slots.assign(size, Slot{});
    auto slot = [&](uint32_t target) -> Slot& {
        for (uint32_t i = hash(target);; i++) {
            Slot& s = g_slots[i & g_mask];
            if (s.target == target || s.target == 0) return s;
        }
    };
    for (size_t i = 0; i < code.function_count; i++) {
        Slot& s = slot(code.functions[i].addr);
        s.target = code.functions[i].addr;
        s.count++;
    }
    uint32_t at = 0;
    for (Slot& s : g_slots) s.first = at, at += s.count, s.count = 0;
    g_candidates.resize(at);
    for (size_t i = 0; i < code.function_count; i++) {
        const NtrFuncEntry& f = code.functions[i];
        Slot& s = slot(f.addr);
        const uint32_t id = f.module >= NTR_MODULE_OVERLAY(0) ? f.module - NTR_MODULE_OVERLAY(0) : ~0u;
        g_candidates[s.first + s.count++] = {f.fn, id < by_id.size() ? by_id[id] : nullptr};
    }
    for (Recent& r : g_recent) r = {};
    g_runtime = ntr_host;
    ntr_host.call = call;
    ntr_host.jump = jump;
}

}  // namespace arm9
