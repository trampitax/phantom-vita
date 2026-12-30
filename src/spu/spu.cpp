#include "spu.hpp"
#include "../play/profile.hpp"

#include "melon_open.hpp"
#include "signal.hpp"
#include "vec.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <utility>

namespace melonDS {
extern int FfccSpuBatch;  // (upstream's patched SPU.cpp: output samples per event)
}

// blip_buf.c's own, which its header keeps closed. Copyright (C) 2003-2009 Shay Green, LGPL 2.1 or later.
namespace {
struct Blip {
    uint64_t factor, offset;
    int avail, size, integrator;
};
constexpr int kTimeBits = 52, kPreShift = 32, kFracBits = kTimeBits - kPreShift, kPhaseBits = 5, kDeltaBits = 15;

// Its step (bl_step), both halves of each phase side by side.
alignas(16) const int16_t kStep[33][16] = {
    {43, -115, 350, -488, 1136, -914, 5861, 21022, 5861, -914, 1136, -488, 350, -115, 43, 0},
    {44, -118, 348, -473, 1076, -799, 5274, 21001, 6464, -1021, 1190, -499, 350, -110, 40, 1},
    {45, -121, 344, -454, 1011, -677, 4706, 20936, 7082, -1119, 1238, -506, 347, -102, 35, 3},
    {46, -122, 336, -431, 942, -549, 4156, 20829, 7713, -1205, 1278, -507, 341, -94, 31, 4},
    {47, -123, 327, -404, 868, -418, 3629, 20679, 8355, -1280, 1312, -504, 333, -85, 26, 6},
    {47, -122, 316, -375, 792, -285, 3124, 20488, 9005, -1339, 1337, -496, 322, -75, 22, 7},
    {47, -120, 303, -344, 714, -151, 2644, 20256, 9660, -1383, 1354, -483, 309, -63, 16, 9},
    {46, -117, 289, -310, 634, -17, 2188, 19985, 10319, -1410, 1362, -464, 292, -49, 9, 11},
    {46, -114, 273, -275, 553, 117, 1758, 19675, 10979, -1419, 1361, -439, 272, -35, 3, 13},
    {44, -108, 255, -237, 471, 247, 1356, 19327, 11638, -1408, 1351, -410, 250, -19, -4, 15},
    {43, -103, 237, -199, 390, 373, 981, 18944, 12293, -1376, 1331, -375, 226, -3, -12, 18},
    {42, -98, 218, -160, 310, 495, 633, 18527, 12942, -1322, 1301, -335, 199, 16, -20, 20},
    {40, -91, 198, -121, 231, 611, 314, 18078, 13582, -1244, 1261, -290, 170, 34, -27, 22},
    {38, -84, 178, -81, 153, 722, 22, 17599, 14210, -1142, 1211, -239, 139, 53, -36, 25},
    {36, -76, 157, -43, 80, 824, -241, 17092, 14824, -1015, 1152, -184, 106, 73, -44, 27},
    {34, -68, 135, -3, 8, 919, -476, 16558, 15422, -862, 1083, -123, 70, 94, -52, 29},
    {32, -61, 115, 34, -60, 1006, -683, 16001, 16001, -683, 1006, -60, 34, 115, -61, 32},
    {29, -52, 94, 70, -123, 1083, -862, 15422, 16558, -476, 919, 8, -3, 135, -68, 34},
    {27, -44, 73, 106, -184, 1152, -1015, 14824, 17092, -241, 824, 80, -43, 157, -76, 36},
    {25, -36, 53, 139, -239, 1211, -1142, 14210, 17599, 22, 722, 153, -81, 178, -84, 38},
    {22, -27, 34, 170, -290, 1261, -1244, 13582, 18078, 314, 611, 231, -121, 198, -91, 40},
    {20, -20, 16, 199, -335, 1301, -1322, 12942, 18527, 633, 495, 310, -160, 218, -98, 42},
    {18, -12, -3, 226, -375, 1331, -1376, 12293, 18944, 981, 373, 390, -199, 237, -103, 43},
    {15, -4, -19, 250, -410, 1351, -1408, 11638, 19327, 1356, 247, 471, -237, 255, -108, 44},
    {13, 3, -35, 272, -439, 1361, -1419, 10979, 19675, 1758, 117, 553, -275, 273, -114, 46},
    {11, 9, -49, 292, -464, 1362, -1410, 10319, 19985, 2188, -17, 634, -310, 289, -117, 46},
    {9, 16, -63, 309, -483, 1354, -1383, 9660, 20256, 2644, -151, 714, -344, 303, -120, 47},
    {7, 22, -75, 322, -496, 1337, -1339, 9005, 20488, 3124, -285, 792, -375, 316, -122, 47},
    {6, 26, -85, 333, -504, 1312, -1280, 8355, 20679, 3629, -418, 868, -404, 327, -123, 47},
    {4, 31, -94, 341, -507, 1278, -1205, 7713, 20829, 4156, -549, 942, -431, 336, -122, 46},
    {3, 35, -102, 347, -506, 1238, -1119, 7082, 20936, 4706, -677, 1011, -454, 344, -121, 45},
    {1, 40, -110, 350, -499, 1190, -1021, 6464, 21001, 5274, -799, 1076, -473, 348, -118, 44},
    {0, 43, -115, 350, -488, 1136, -914, 5861, 21022, 5861, -914, 1136, -488, 350, -115, 43},
};
}  // namespace

namespace spu {

Counts counts;

namespace {

using melonDS::SPU;
using melonDS::SPUChannel;
using s8 = int8_t;
using s16 = int16_t;
using s32 = int32_t;
using s64 = int64_t;
using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;

#define INLINE __attribute__((always_inline)) inline

bool g_ours = true;
void (*g_after)(SPU&) = nullptr;

constexpr int kBlock = 32;

// ---- one channel ----

// The 16 bytes or less that SPUChannel::FIFO_BufferData reads next, from where `offset` is. False: none (the end).
struct Burst {
    u32 offset, bytes;
};
INLINE bool next_burst(const SPUChannel& c, u32 offset, Burst& b) {
    const u32 total = c.LoopPos + c.Length;
    if (offset >= total) {
        const u32 repeat = (c.Cnt >> 27) & 3;
        if (repeat & 1) offset = c.LoopPos;
        else if (repeat & 2) return false;
    }
    b = {offset, offset + 16 > total ? total - offset : 16};
    return true;
}

// The bursts a mix may come to read, copied from memory beforehand, for the thread.
constexpr int kBursts = 96;
struct Copied {
    int count, used;
    u32 words[kBursts * 4];
} copied[16];
bool g_from_copy = false;

// What the capture units write in a mix made by the thread: kept, and written to memory by the emulation when it takes the mix
// (finish). Until then only the mix itself can look for it.
constexpr int kMostWritten = 256;
struct {
    int count;
    u32 at[kMostWritten], word[kMostWritten];
} written;

void refill_from_copy(SPUChannel& c) {
    Copied& k = copied[c.Num];
    Burst b;
    if (!next_burst(c, c.FIFOReadOffset, b)) return;
    if (k.used == k.count) {
        counts.unforeseen++;
        c.FIFO_BufferData();
        return;
    }
    const u32* from = &k.words[4 * k.used++];
    for (u32 i = 0; i < b.bytes; i += 4) {
        u32 word = *from++;
        for (int w = 0; w < written.count; w++)  // (the same mix wrote it after the copy was made)
            if (written.at[w] == c.SrcAddr + b.offset + i) word = written.word[w];
        c.FIFO[c.FIFOWritePos] = word;
        c.FIFOWritePos = (c.FIFOWritePos + 1) & 7;
    }
    c.FIFOReadOffset = b.offset + b.bytes;
    c.FIFOLevel += b.bytes;
}

// How many times a timer overflows in `cycles`, at most.
u32 overflows(u32 timer, u32 reload, u32 cycles) {
    const u32 end = std::max(timer, reload) + cycles;
    return end >> 16 ? (end - 0x10000) / (0x10000 - reload) + 1 : 0;
}

// Copies what `c` may read in a mix of `cycles` in all. False if that is too much, or hard to tell.
bool copy_ahead(SPUChannel& c, u32 cycles) {
    Copied& k = copied[c.Num];
    k.count = k.used = 0;
    const u32 type = (c.Cnt >> 29) & 3;
    if (!(c.Cnt >> 31) || type == 3 || c.Length + c.LoopPos < 16) return true;
    if (c.Length < 16) return false;
    const u32 steps = overflows(c.Timer, c.TimerReload, cycles);
    if (steps > 1024) return false;
    // (ADPCM: the header, and one byte more at each loop)
    const u32 bytes = type == 0 ? steps : type == 1 ? 2 * steps : steps / 2 + steps / 32 + 6;
    // (a read may call for a burst, and a loop's last one may be short)
    const u32 bursts = 2 * (bytes / 16) + 4 + (c.KeyOn ? 2 : 0);
    if (bursts > u32(kBursts)) return false;
    const melonDS::NDS& n = c.NDS;
    u32 offset = c.KeyOn ? 0 : c.FIFOReadOffset;
    Burst b;
    for (; k.count < int(bursts) && next_burst(c, offset, b); k.count++) {
        const u32 addr = c.SrcAddr + b.offset;
        u32* const to = &k.words[4 * k.count];
        if (addr >> 24 == 2 && (addr + 12) >> 24 == 2 && b.bytes == 16 && (addr & n.MainRAMMask) + 16 <= n.MainRAMMask + 1)
            std::memcpy(to, n.MainRAM + (addr & n.MainRAMMask), 16);
        else
            for (u32 i = 0; i < b.bytes; i += 4) to[i / 4] = addr >= 0x4000 ? c.NDS.ARM7Read32(addr + i) : 0;
        offset = b.offset + b.bytes;
    }
    return true;
}

// 16 bytes more for the channel's FIFO (SPUChannel::FIFO_BufferData, with main RAM read directly).
void refill(SPUChannel& c) {
    if (g_from_copy) return refill_from_copy(c);
    const u32 total = c.LoopPos + c.Length;
    const u32 addr = c.SrcAddr + c.FIFOReadOffset;
    if (addr >> 24 != 2 || (addr + 12) >> 24 != 2 || c.FIFOReadOffset + 16 > total) {
        c.FIFO_BufferData();
        return;
    }
    const melonDS::NDS& n = c.NDS;
    for (u32 i = 0; i < 16; i += 4) {
        std::memcpy(&c.FIFO[c.FIFOWritePos], n.MainRAM + ((addr + i) & n.MainRAMMask), 4);
        c.FIFOWritePos = (c.FIFOWritePos + 1) & 7;
    }
    c.FIFOReadOffset += 16;
    c.FIFOLevel += 16;
}

template <typename T>
INLINE T read(SPUChannel& c) {
    T v;
    std::memcpy(&v, reinterpret_cast<const u8*>(c.FIFO) + c.FIFOReadPos, sizeof v);
    c.FIFOReadPos = (c.FIFOReadPos + sizeof v) & 0x1F;
    c.FIFOLevel -= sizeof v;
    if (c.FIFOLevel <= 16) refill(c);
    return v;
}

// The end of the sound: true if it goes on from the loop's start (or past its end, with neither mode set).
INLINE bool goes_on(SPUChannel& c, bool& loops) {
    const u32 repeat = (c.Cnt >> 27) & 3;
    loops = repeat & 1;
    if (loops || !(repeat & 2)) return true;
    c.CurSample = 0;
    c.Cnt &= ~(1u << 31);
    return false;
}

struct Adpcm {
    s32 value, index;
    u32 byte;
};

INLINE void next_adpcm(SPUChannel& c, Adpcm& a) {
    const s32 pos = ++c.Pos;
    if (pos < 8) {
        if (pos == 0) {
            const u32 header = read<u32>(c);
            a.value = s16(header);
            a.index = std::min<s32>((header >> 16) & 0x7F, 88);
            c.ADPCMValLoop = a.value;
            c.ADPCMIndexLoop = a.index;
        }
        return;
    }
    if (u32(pos >> 1) >= c.LoopPos + c.Length) {
        bool loops;
        if (!goes_on(c, loops)) return;
        if (loops) {
            c.Pos = s32(c.LoopPos << 1);
            a.value = c.ADPCMValLoop;
            a.index = c.ADPCMIndexLoop;
            a.byte = read<u8>(c);
        }
    } else {
        if (!(pos & 1)) a.byte = read<u8>(c);
        else a.byte >>= 4;
        const u32 step = SPUChannel::ADPCMTable[a.index];
        s32 diff = s32(step >> 3);
        if (a.byte & 1) diff += step >> 2;
        if (a.byte & 2) diff += step >> 1;
        if (a.byte & 4) diff += step;
        if (a.byte & 8) a.value = std::max(a.value - diff, -0x7FFF);
        else a.value = std::min(a.value + diff, 0x7FFF);
        const s32 index = a.index + SPUChannel::ADPCMIndexTable[a.byte & 7];
        a.index = index < 0 ? 0 : index > 88 ? 88 : index;
        if (u32(pos) == c.LoopPos << 1) {
            c.ADPCMValLoop = a.value;
            c.ADPCMIndexLoop = a.index;
        }
    }
    c.CurSample = s16(a.value);
}

template <int type>
INLINE void next_sample(SPUChannel& c, Adpcm& a) {
    if (type == 2) return next_adpcm(c, a);
    if (type == 0 || type == 1) {
        if (++c.Pos < 0) return;
        if ((u32(c.Pos) << type) >= c.LoopPos + c.Length) {
            bool loops;
            if (!goes_on(c, loops)) return;
            if (loops) c.Pos = s32(c.LoopPos >> type);
        }
        c.CurSample = type ? read<s16>(c) : s16(read<s8>(c) << 8);
    } else if (type == 3) {
        c.Pos++;
        c.CurSample = SPUChannel::PSGTable[(c.Cnt >> 24) & 7][c.Pos & 7];
    } else {
        const bool low = c.NoiseVal & 1;
        c.NoiseVal = u16((c.NoiseVal >> 1) ^ (low ? 0x6000 : 0));
        c.CurSample = low ? -0x7FFF : 0x7FFF;
    }
}

// The channel's next n samples, at its volume, handed one by one to put(i, sample). Nothing once it has ended.
template <int type, typename Put>
void run(SPUChannel& c, int n, u32 cycles, Put put) {
    if (type < 3 && c.Length + c.LoopPos < 16) return;
    if (c.KeyOn) {
        if (g_from_copy && type < 3) {  // (Start, its two bursts from the copy)
            const u32 cnt = c.Cnt;
            c.Cnt |= 3u << 29;  // (as if it had nothing to read)
            c.Start();
            c.Cnt = cnt;
            c.Pos = -3;
            refill(c);
            refill(c);
        } else {
            c.Start();
        }
        c.KeyOn = false;
    }
    Adpcm a{c.ADPCMVal, c.ADPCMIndex, c.ADPCMCurByte};
    u32 timer = c.Timer;
    const u32 reload = c.TimerReload;
    for (int i = 0; i < n; i++) {
        timer += cycles;
        while (timer >> 16) {
            timer = reload + (timer - 0x10000);
            next_sample<type>(c, a);
            if (!(c.Cnt >> 31)) goto ended;
        }
        put(i, (s32(c.CurSample) << c.VolumeShift) * c.Volume);
    }
ended:
    c.Timer = timer;
    c.ADPCMVal = a.value;
    c.ADPCMIndex = a.index;
    c.ADPCMCurByte = u8(a.byte);
}

template <typename Put>
INLINE void run_any(SPUChannel& c, int n, u32 cycles, Put put) {
    if (!(c.Cnt >> 31)) return;
    switch ((c.Cnt >> 29) & 3) {
    case 0: run<0>(c, n, cycles, put); break;
    case 1: run<1>(c, n, cycles, put); break;
    case 2: run<2>(c, n, cycles, put); break;
    default:
        if (c.Num >= 14) run<4>(c, n, cycles, put);
        else if (c.Num >= 8) run<3>(c, n, cycles, put);
    }
}

// ---- the mix ----

// How many samples can be made before a capture unit writes to memory, that one included.
int until_write(const melonDS::SPUCaptureUnit& u, int n, u32 cycles) {
    if (!(u.Cnt & 0x80)) return n;
    const int size = u.Cnt & 8 ? 1 : 2;
    u32 level = u.FIFOLevel, timer = u.Timer;
    s32 pos = u.Pos;
    for (int i = 0; i < n; i++) {
        timer += cycles;
        while (timer >> 16) {
            timer = u.TimerReload + (timer - 0x10000);
            level += size;
            pos += size;
            if (level >= 16 || u32(pos) >= u.Length) return i + 1;
        }
    }
    return n;
}

// SPUCaptureUnit::FIFO_FlushData and Run.
void flush(melonDS::SPUCaptureUnit& u) {
    for (int i = 0; i < 4; i++) {
        const u32 at = u.DstAddr + u.FIFOWriteOffset;
        if (g_from_copy) written.at[written.count] = at, written.word[written.count++] = u.FIFO[u.FIFOReadPos];
        else u.NDS.ARM7Write32(at, u.FIFO[u.FIFOReadPos]);
        u.FIFOReadPos = (u.FIFOReadPos + 1) & 3;
        u.FIFOLevel -= 4;
        u.FIFOWriteOffset += 4;
        if (u.FIFOWriteOffset >= u.Length) {
            u.FIFOWriteOffset = 0;
            break;
        }
    }
}
INLINE void capture(melonDS::SPUCaptureUnit& u, u32 cycles, s32 sample) {
    u.Timer += cycles;
    while (u.Timer >> 16) {
        u.Timer = u.TimerReload + (u.Timer - 0x10000);
        u8* const to = reinterpret_cast<u8*>(u.FIFO) + u.FIFOWritePos;
        const u32 size = u.Cnt & 8 ? 1 : 2;
        if (size == 1) {
            *to = u8(sample >> 8);
        } else {
            const s16 v = s16(sample);
            std::memcpy(to, &v, 2);
        }
        u.FIFOWritePos = (u.FIFOWritePos + size) & 0xF;
        u.FIFOLevel += size;
        if (u.FIFOLevel >= 16) flush(u);
        u.Pos += size;
        if (u32(u.Pos) >= u.Length) {
            if (u.FIFOLevel >= 4) flush(u);
            if (u.Cnt & 4) {
                u.Cnt &= 0x7F;
                return;
            }
            u.Pos = 0;
        }
    }
}
// Whether what a unit may write in a mix of `cycles` in all has room.
bool room_for(const melonDS::SPUCaptureUnit& u, u32 cycles) {
    if (!(u.Cnt & 0x80)) return true;
    if (u.Length < 16) return false;
    const u32 steps = overflows(u.Timer, u.TimerReload, cycles);
    return 2 * steps / 4 + 8 <= u32(kMostWritten) / 2;
}

INLINE s32 scaled(s32 v, s32 by, int shift) { return s32((s64(v) * by) >> shift); }
INLINE s32 clamp16(s32 v) { return v < -0x8000 ? -0x8000 : v > 0x7FFF ? 0x7FFF : v; }

INLINE void add_delta(blip_t* blip, u32 time, s32 delta) {
    Blip* const b = reinterpret_cast<Blip*>(blip);
    const u32 fixed = u32((time * b->factor + b->offset) >> kPreShift);
    s32* out = reinterpret_cast<s32*>(b + 1) + b->avail + (fixed >> kFracBits);
    const int phase = (fixed >> (kFracBits - kPhaseBits)) & ((1 << kPhaseBits) - 1);
    const s32 part = (fixed >> (kFracBits - kPhaseBits - kDeltaBits)) & ((1 << kDeltaBits) - 1);
    const s32 second = (delta * part) >> kDeltaBits;
    const s32 first = delta - second;
    const s16 *p = kStep[phase], *q = kStep[phase + 1];
    for (int i = 0; i < 16; i += 4)
        vst1q_s32(out + i, vmlaq_n_s32(vmlaq_n_s32(vld1q_s32(out + i), vmovl_s16(vld1_s16(p + i)), first),
                                       vmovl_s16(vld1_s16(q + i)), second));
}

void mix_block(SPU& s, int n, u32 cycles) {
    s32 left[kBlock] = {}, right[kBlock] = {};
    const bool on = s.Cnt & (1 << 15);
    if (on) {
        // Channels 1 and 3 can be left out of the mix, and heard (on either side) in its place.
        const u32 alone = s.Cnt & 0x0F00;
        s32 ch1[kBlock], ch3[kBlock];
        if (alone) {
            std::memset(ch1, 0, sizeof ch1);
            std::memset(ch3, 0, sizeof ch3);
        }
        for (SPUChannel& c : s.Channels) {
            const s32 pan = c.Pan;
            const bool mixed = !(c.Num == 1 && (s.Cnt & (1 << 12))) && !(c.Num == 3 && (s.Cnt & (1 << 13)));
            s32* const own = !alone ? nullptr : c.Num == 1 ? ch1 : c.Num == 3 ? ch3 : nullptr;
            if (mixed && !own) {
                run_any(c, n, cycles, [&](int i, s32 v) {
                    left[i] += scaled(v, 128 - pan, 10);
                    right[i] += scaled(v, pan, 10);
                });
            } else {
                run_any(c, n, cycles, [&](int i, s32 v) {
                    if (own) own[i] = v;
                    if (!mixed) return;
                    left[i] += scaled(v, 128 - pan, 10);
                    right[i] += scaled(v, pan, 10);
                });
            }
        }
        for (int u = 0; u < 2; u++) {
            const s32* from = u ? right : left;
            for (int i = 0; i < n && (s.Capture[u].Cnt & 0x80); i++) capture(s.Capture[u], cycles, clamp16(from[i] >> 8));
        }
        if (alone) {
            const s32 pan1 = s.Channels[1].Pan, pan3 = s.Channels[3].Pan;
            const u32 l = (alone >> 8) & 3, r = alone >> 10;
            for (int i = 0; i < n; i++) {
                if (l) left[i] = (l & 1 ? scaled(ch1[i], 128 - pan1, 10) : 0) + (l & 2 ? scaled(ch3[i], 128 - pan3, 10) : 0);
                if (r) right[i] = (r & 1 ? scaled(ch1[i], pan1, 10) : 0) + (r & 2 ? scaled(ch3[i], pan3, 10) : 0);
            }
        }
    }

    const s32 bias = s.ApplyBias ? (s.Bias << 6) - 0x8000 : 0;
    const s32 keep = s.Mute ? 0 : s.Degrade10Bit ? 0xFFC0 : 0xFFFF;
    for (int i = 0; i < n; i++) {
        const s16 l = s16(clamp16((scaled(left[i], s.MasterVolume, 7) >> 8) + bias) & keep);
        const s16 r = s16(clamp16((scaled(right[i], s.MasterVolume, 7) >> 8) + bias) & keep);
        s.BlipTimer += cycles;
        if (l != s.OutputLastSamples[0]) add_delta(s.BlipLeft, s.BlipTimer, l - s.OutputLastSamples[0]);
        if (r != s.OutputLastSamples[1]) add_delta(s.BlipRight, s.BlipTimer, r - s.OutputLastSamples[1]);
        s.OutputLastSamples[0] = l;
        s.OutputLastSamples[1] = r;
        if (s.BlipTimer >= 512 * 128) s.BufferAudio();
    }
}

void mix_all(SPU& s, int batch, u32 cycles) {
    for (int left = batch; left > 0;) {
        int count = std::min(left, kBlock);
        if (s.Cnt & (1 << 15))
            for (const auto& u : s.Capture) count = until_write(u, count, cycles);
        mix_block(s, count, cycles);
        left -= count;
    }
}

// ---- the thread ----

enum { kIdle, kGiven, kBegun };
std::atomic<int> g_state{kIdle};
gx::Signal* g_signal = nullptr;  // (never destroyed: the thread waits on it to the end of the program)
bool g_threaded = false;
struct {
    SPU* spu;
    int batch;
    u32 cycles;
    bool captures;
} g_job;
// Samples owed: their event came with the mix before them still in hand, and nothing in between that they depend on. They go
// with the next mix that is given, or are made by whoever needs them (finish).
constexpr int kMostOwed = 96;
int g_owed = 0;

// The mix that was given, if nobody has begun it.
bool begin_job() {
    int given = kGiven;
    if (!g_state.compare_exchange_strong(given, kBegun)) return false;
    g_from_copy = true;
    mix_all(*g_job.spu, g_job.batch, g_job.cycles);
    g_from_copy = false;
    g_state.store(kIdle);
    return true;
}

[[noreturn]] void thread_loop() {
    for (;;) {
        g_signal->wait();
        begin_job();
    }
}

void start_thread() {
    g_signal = new gx::Signal;
#ifdef __vita__
    // (before the others: it has little to do, and soon after someone waits for it)
    const SceUID t = sceKernelCreateThread(
        "sound mix", [](SceSize, void*) -> int { thread_loop(); }, 0x10000100 - 16, 64 * 1024, 0, 0, nullptr);
    const int r = t < 0 ? t : sceKernelStartThread(t, 0, nullptr);
    if (r < 0) {
        std::fprintf(stderr, "spu: cannot start the mixing thread (0x%08x); working without it\n", unsigned(r));
        g_threaded = false;
    }
#else
    std::thread(thread_loop).detach();
#endif
}

// The sound program's side while a mix is in hand: the channels' controls as they will be after it, and its writes.
struct Program {
    u32 cnt[16];
    bool certain[16];  // (the mix does not end the sound, whatever it is)
    int count = 0;
    struct Write {
        u32 addr, v;
        int size;
    } writes[256];

    void look(const SPU& s, u32 cycles) {
        const bool on = s.Cnt & (1 << 15);
        for (int i = 0; i < 16; i++) {
            const SPUChannel& c = s.Channels[i];
            cnt[i] = c.Cnt;
            const u32 repeat = (c.Cnt >> 27) & 3, type = (c.Cnt >> 29) & 3;
            certain[i] = !on || !(c.Cnt >> 31) || repeat != 2 || type == 3 || c.Length + c.LoopPos < 16;
            if (certain[i]) continue;
            const s64 all = s64(c.LoopPos) + c.Length, end = type == 0 ? all : type == 1 ? all / 2 : all * 2;
            const s64 steps = overflows(c.KeyOn ? c.TimerReload : c.Timer, c.TimerReload, cycles);
            certain[i] = (c.KeyOn ? -3 : c.Pos) + steps + 2 < end;
        }
    }
} program;

// Gives the mix to the thread. False if it has to be done here.
bool give(SPU& s, int batch, u32 cycles) {
    if (s.Cnt & (1 << 15)) {
        for (const auto& u : s.Capture)
            if (!room_for(u, cycles * u32(batch))) return false;
        for (SPUChannel& c : s.Channels)
            if (!copy_ahead(c, cycles * u32(batch))) return false;
    }
    program.look(s, cycles * u32(batch + kMostOwed));
    g_job = {&s, batch, cycles, (s.Cnt & (1 << 15)) && ((s.Capture[0].Cnt | s.Capture[1].Cnt) & 0x80)};
    g_state.store(kGiven);
    g_signal->post();
    counts.given++;
    return true;
}

void mix(void* that, u32 cycles) {
    SPU& s = *static_cast<SPU*>(that);
    melonDS::NDS& n = s.NDS;
    const int batch = std::max(melonDS::FfccSpuBatch, 1);
    const bool known = g_ours && s.Channels[0].InterpType == melonDS::AudioInterpolation::None && n.ConsoleType == 0;
    if (!known) {  // (or interpolated, or the DSi's)
        finish();
        s.Mix(cycles);
        if (g_after) g_after(s);
        return;
    }
    counts.mixes++;
    if (g_state.load(std::memory_order_acquire) != kIdle && g_job.spu == &s && g_job.cycles == cycles && !g_job.captures &&
        !program.count && g_owed + batch <= kMostOwed) {
        g_owed += batch;
        counts.owed++;
    } else {
        const profile::Phase phase("sound: waiting for its thread, or mixing here");
        settle();
        const int all = std::exchange(g_owed, 0) + batch;
        if (!g_threaded || !give(s, all, cycles)) mix_all(s, all, cycles);
    }
    if (n.Mic.OpenMask) {
        for (int i = 0; i < batch; i++) n.Mic.Advance(cycles << 1);
    } else {
        n.Mic.CycleCount = 0;
    }
    n.ScheduleEvent(melonDS::Event_SPU, true, s.MixInterval * batch, 0, s.MixInterval >> 1);
    if (g_after) finish(), g_after(s);
}

void program_writes();

// Whether the program need not wait for the mix in hand, if there is one.
bool tell(u32 addr, u32& v) {
    const u32 i = (addr >> 4) & 15;
    if (addr - 0x04000400u >= 0x100 || (addr & 0xC) || g_state.load(std::memory_order_acquire) == kIdle || !program.certain[i]) return false;
    v = program.cnt[i] >> (8 * (addr & 3));
    counts.told++;
    return true;
}
bool put_by(u32 addr, u32 v, int size) {
    if (addr - 0x04000400u >= 0x100 || g_state.load(std::memory_order_acquire) == kIdle || g_owed ||
        program.count == int(std::size(program.writes)))
        return false;
    program.writes[program.count++] = {addr, v, size};
    if (!(addr & 0xC)) {  // (SPUChannel::SetCnt)
        u32& cnt = program.cnt[(addr >> 4) & 15];
        const u32 at = 8 * (addr & 3), mask = (size == 4 ? ~0u : (1u << (8 * size)) - 1) << at;
        cnt = ((cnt & ~mask) | (v << at & mask)) & 0xFF7F837F;
    }
    counts.put_by++;
    return true;
}

}  // namespace

void settle() {
    if (g_state.load(std::memory_order_acquire) != kIdle) {
        const auto t0 = std::chrono::steady_clock::now();
        const bool ours = begin_job();
        if (!ours)
            while (g_state.load(std::memory_order_acquire) != kIdle) gx::spin();
        (ours ? counts.taken_back : counts.waits)++;
        (ours ? counts.taken_back_us : counts.waits_us) +=
            uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
    }
    if (const int count = written.count) {
        written.count = 0;
        for (int i = 0; i < count; i++) g_job.spu->NDS.ARM7Write32(written.at[i], written.word[i]);
    }
    if (program.count) program_writes();
}

void finish_recorded() {
    if (g_job.captures) finish();
}

void finish() {
    settle();
    if (g_owed) mix_all(*g_job.spu, std::exchange(g_owed, 0), g_job.cycles);
}

void install(melonDS::NDS& n, bool ours, bool threaded, void (*after)(SPU&)) {
    finish();
    g_ours = ours;
    g_after = after;
    g_threaded = threaded && ours;
    if (g_threaded && !g_signal) start_thread();
    n.SchedList[melonDS::Event_SPU].Funcs[0] = mix;
}

}  // namespace spu

// Everything of melonDS's that touches the SPU's state, after the mix in hand (linked with -Wl,--wrap).
#define AFTER_MIX(ret, sym, params, args)           \
    extern "C" ret __real_##sym params;             \
    extern "C" ret __wrap_##sym params {            \
        spu::finish();                              \
        return __real_##sym args;                   \
    }
// The sound program's reads and writes of the registers, which need not always wait.
#define PROGRAM_READ(type, sym)                                             \
    extern "C" type __real_##sym(melonDS::SPU* s, uint32_t a);              \
    extern "C" type __wrap_##sym(melonDS::SPU* s, uint32_t a) {             \
        uint32_t v;                                                         \
        if (spu::tell(a, v)) return type(v);                                \
        spu::finish();                                                      \
        return __real_##sym(s, a);                                          \
    }
#define PROGRAM_WRITE(type, sym)                                            \
    extern "C" void __real_##sym(melonDS::SPU* s, uint32_t a, type v);      \
    extern "C" void __wrap_##sym(melonDS::SPU* s, uint32_t a, type v) {     \
        if (spu::put_by(a, v, sizeof v)) return;                            \
        spu::finish();                                                      \
        __real_##sym(s, a, v);                                              \
    }
PROGRAM_READ(uint8_t, _ZN7melonDS3SPU5Read8Ej)
PROGRAM_READ(uint16_t, _ZN7melonDS3SPU6Read16Ej)
PROGRAM_READ(uint32_t, _ZN7melonDS3SPU6Read32Ej)
PROGRAM_WRITE(uint8_t, _ZN7melonDS3SPU6Write8Ejh)
PROGRAM_WRITE(uint16_t, _ZN7melonDS3SPU7Write16Ejt)
PROGRAM_WRITE(uint32_t, _ZN7melonDS3SPU7Write32Ejj)
AFTER_MIX(void, _ZN7melonDS3SPU11SetPowerCntEj, (melonDS::SPU* s, uint32_t v), (s, v))
AFTER_MIX(void, _ZN7melonDS3SPU7SetBiasEt, (melonDS::SPU* s, uint16_t v), (s, v))
AFTER_MIX(void, _ZN7melonDS3SPU5ResetEv, (melonDS::SPU* s), (s))
AFTER_MIX(void, _ZN7melonDS3SPU4StopEv, (melonDS::SPU* s), (s))
AFTER_MIX(void, _ZN7melonDS3SPU11DoSavestateEPNS_9SavestateE, (melonDS::SPU* s, melonDS::Savestate* f), (s, f))
// (What comes out is taken each refresh: what is owed is in the next one's.)
extern "C" int __real__ZNK7melonDS3SPU13GetOutputSizeEv(const melonDS::SPU* s);
extern "C" int __wrap__ZNK7melonDS3SPU13GetOutputSizeEv(const melonDS::SPU* s) { return spu::settle(), __real__ZNK7melonDS3SPU13GetOutputSizeEv(s); }
extern "C" int __real__ZN7melonDS3SPU10ReadOutputEPsi(melonDS::SPU* s, int16_t* to, int n);
extern "C" int __wrap__ZN7melonDS3SPU10ReadOutputEPsi(melonDS::SPU* s, int16_t* to, int n) { return spu::settle(), __real__ZN7melonDS3SPU10ReadOutputEPsi(s, to, n); }
AFTER_MIX(void, _ZN7melonDS3SPUD1Ev, (melonDS::SPU* s), (s))

namespace spu {
namespace {
void program_writes() {
    const int count = program.count;
    program.count = 0;
    for (int i = 0; i < count; i++) {
        const Program::Write& w = program.writes[i];
        if (w.size == 1) __real__ZN7melonDS3SPU6Write8Ejh(g_job.spu, w.addr, uint8_t(w.v));
        else if (w.size == 2) __real__ZN7melonDS3SPU7Write16Ejt(g_job.spu, w.addr, uint16_t(w.v));
        else __real__ZN7melonDS3SPU7Write32Ejj(g_job.spu, w.addr, w.v);
    }
}
}  // namespace
}  // namespace spu
