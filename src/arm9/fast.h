/* What tools/arm9_opt.py's version of the recompiled game is written in (see there): included after funcs.h.
 *
 * In every function: c, the NtrCpu; pages, its page table (the write table holds the same, and neither ever moves:
 * RuntimeImpl::map_pages); cy, the cycles not yet in c->cycles; r0-r14, fn fz fc fv, the guest's registers and flags. */
#ifndef PH_ARM9_FAST_H
#define PH_ARM9_FAST_H

void ph_sea_strip(NtrCpu* c);  /* (src/arm9/waves.cpp) */

typedef uint32_t __attribute__((may_alias)) FastWord;
typedef uint16_t __attribute__((may_alias)) FastHalf;

#define LIKELY(x) __builtin_expect(!!(x), 1)
#define INLINE static inline __attribute__((always_inline))
/* out of the way of the code that runs */
#define COLD static __attribute__((noinline, cold, unused))

/* The profiler (PH_PROFILE, src/play/profile.cpp): each function's name on its fiber's stack while it runs, for a
 * thread to sample. Taken off as the function leaves, by whichever return. */
#ifdef PH_PROFILE
enum { PH_PROF_DEPTH = 128 };
typedef struct PhProfStack {
    const char* at[PH_PROF_DEPTH];
    volatile int depth;
} PhProfStack;
extern PhProfStack* volatile ph_prof_now;
static inline int ph_prof_enter(const char* name) {
    PhProfStack* s = ph_prof_now;
    const int d = s->depth;
    if (d >= 0 && d < PH_PROF_DEPTH) s->at[d] = name;
    s->depth = d + 1;
    return 0;
}
static inline void ph_prof_leave(int* unused) {
    (void)unused;
    ph_prof_now->depth--;
}
#define PH_PROF_ENTER() ; int ph_prof_mark __attribute__((cleanup(ph_prof_leave), unused)) = ph_prof_enter(__func__)
#else
#define PH_PROF_ENTER()
#endif

#define FAST_ENTER()                                \
    const uint32_t entry_lr = R(14);                \
    uint8_t* const* const pages = c->read_pages;    \
    uint32_t cy = 0;                                \
    (void)entry_lr, (void)pages PH_PROF_ENTER()
#define SYNC() (c->cycles += cy, cy = 0)
/* The poll changes none of the guest's registers: an IRQ gives them back as they were. */
#define FAST_POLL(save)                                                \
    do {                                                               \
        SYNC();                                                        \
        if (!LIKELY(c->cycles < c->next_event)) { save; ntr_poll(c); } \
    } while (0)

/* ---- memory off the page table: the bus, with the cycle count brought up to date ---- */
COLD uint32_t slow_rd32(NtrCpu* c, uint32_t a, uint32_t cy) { c->cycles += cy; return ntr_read32_slow(c, a & ~3u); }
COLD uint32_t slow_rd16(NtrCpu* c, uint32_t a, uint32_t cy) { c->cycles += cy; return ntr_read16_slow(c, a & ~1u); }
COLD uint32_t slow_rd8(NtrCpu* c, uint32_t a, uint32_t cy) { c->cycles += cy; return ntr_read8_slow(c, a); }
COLD void slow_wr32(NtrCpu* c, uint32_t a, uint32_t v, uint32_t cy) { c->cycles += cy; ntr_write32_slow(c, a & ~3u, v); }
COLD void slow_wr16(NtrCpu* c, uint32_t a, uint32_t v, uint32_t cy) { c->cycles += cy; ntr_write16_slow(c, a & ~1u, v & 0xFFFF); }
COLD void slow_wr8(NtrCpu* c, uint32_t a, uint32_t v, uint32_t cy) { c->cycles += cy; ntr_write8_slow(c, a, v & 0xFF); }
COLD void slow_ldm(NtrCpu* c, uint32_t a, uint32_t* v, uint32_t n, uint32_t cy) {
    c->cycles += cy;
    for (uint32_t i = 0; i < n; i++) v[i] = ntr_rd32(c, a + i * 4);
}
COLD void slow_stm(NtrCpu* c, uint32_t a, const uint32_t* v, uint32_t n, uint32_t cy) {
    c->cycles += cy;
    for (uint32_t i = 0; i < n; i++) ntr_wr32(c, a + i * 4, v[i]);
}

#define PAGE(a) pages[(a) >> NTR_PAGE_SHIFT]
#define READ(a, type, align, slow, save)                                  \
    ({                                                                    \
        const uint32_t a_ = (a);                                          \
        const uint8_t* const p_ = PAGE(a_);                               \
        uint32_t v_;                                                      \
        if (LIKELY(p_)) v_ = *(const type*)(p_ + (a_ & (0xFFFu & ~(align)))); \
        else { save; v_ = slow(c, a_, cy); cy = 0; }                      \
        v_;                                                               \
    })
#define WRITE(a, v, type, align, slow)                                    \
    do {                                                                  \
        const uint32_t a_ = (a), v_ = (v);                                \
        uint8_t* const p_ = PAGE(a_);                                     \
        if (LIKELY(p_)) *(type*)(p_ + (a_ & (0xFFFu & ~(align)))) = (type)v_; \
        else { slow(c, a_, v_, cy); cy = 0; }                             \
    } while (0)
INLINE uint32_t fast_turn(uint32_t v, uint32_t a) {  /* (LDR of an address that is not a multiple of 4) */
    const uint32_t s = (a & 3) * 8;
    return (v >> s) | (v << (-s & 31));
}
#define FAST_rd32(a) READ(a, FastWord, 3u, slow_rd32, )
#define FAST_rd16(a) READ(a, FastHalf, 1u, slow_rd16, )
#define FAST_rd8(a) READ(a, uint8_t, 0u, slow_rd8, )
#define FAST_ldr(a) ({ const uint32_t l_ = (a); fast_turn(FAST_rd32(l_), l_); })
#define FAST_wr32(a, v) WRITE(a, v, FastWord, 3u, slow_wr32)
#define FAST_wr16(a, v) WRITE(a, v, FastHalf, 1u, slow_wr16)
#define FAST_wr8(a, v) WRITE(a, v, uint8_t, 0u, slow_wr8)
/* (in a loop that may be waiting for the hardware: src/gx/bus.cpp looks at the registers) */
#define WAIT_rd32(save, a) READ(a, FastWord, 3u, slow_rd32, save)
#define WAIT_rd16(save, a) READ(a, FastHalf, 1u, slow_rd16, save)
#define WAIT_ldr(save, a) ({ const uint32_t l_ = (a); fast_turn(WAIT_rd32(save, l_), l_); })

/* ---- n words one after another at ea, which ends up past them: looked up once where they share a page ---- */
#define WORDS(ea, n, fast, ...)                                                         \
    do {                                                                                \
        uint8_t* const p_ = PAGE(ea);                                                   \
        const uint32_t o_ = (ea) & 0xFFCu;                                              \
        if (LIKELY(p_ && o_ <= 0x1000u - 4u * (n))) { FastWord* const q_ = (FastWord*)(p_ + o_); fast; } \
        else { __VA_ARGS__; cy = 0; }                                                          \
        (ea) += 4u * (n);                                                               \
    } while (0)
#define STM_(c, ea, n, fast, ...) \
    WORDS(ea, n, fast, const uint32_t t_[n] = {__VA_ARGS__}; slow_stm(c, ea, t_, n, cy))
#define LDM_(c, ea, n, fast, back) WORDS(ea, n, fast, uint32_t t_[n]; slow_ldm(c, ea, t_, n, cy); back)
#define STM2(c, ea, r0_, r1_) STM_(c, ea, 2u, q_[0] = r0_; q_[1] = r1_;, r0_, r1_)
#define LDM2(c, ea, r0_, r1_) LDM_(c, ea, 2u, r0_ = q_[0]; r1_ = q_[1];, r0_ = t_[0]; r1_ = t_[1];)
#define STM3(c, ea, r0_, r1_, r2_) STM_(c, ea, 3u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_;, r0_, r1_, r2_)
#define LDM3(c, ea, r0_, r1_, r2_) LDM_(c, ea, 3u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2];)
#define STM4(c, ea, r0_, r1_, r2_, r3_) STM_(c, ea, 4u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_;, r0_, r1_, r2_, r3_)
#define LDM4(c, ea, r0_, r1_, r2_, r3_) LDM_(c, ea, 4u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3];)
#define STM5(c, ea, r0_, r1_, r2_, r3_, r4_) STM_(c, ea, 5u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_; q_[4] = r4_;, r0_, r1_, r2_, r3_, r4_)
#define LDM5(c, ea, r0_, r1_, r2_, r3_, r4_) LDM_(c, ea, 5u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3]; r4_ = q_[4];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3]; r4_ = t_[4];)
#define STM6(c, ea, r0_, r1_, r2_, r3_, r4_, r5_) STM_(c, ea, 6u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_; q_[4] = r4_; q_[5] = r5_;, r0_, r1_, r2_, r3_, r4_, r5_)
#define LDM6(c, ea, r0_, r1_, r2_, r3_, r4_, r5_) LDM_(c, ea, 6u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3]; r4_ = q_[4]; r5_ = q_[5];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3]; r4_ = t_[4]; r5_ = t_[5];)
#define STM7(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_) STM_(c, ea, 7u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_; q_[4] = r4_; q_[5] = r5_; q_[6] = r6_;, r0_, r1_, r2_, r3_, r4_, r5_, r6_)
#define LDM7(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_) LDM_(c, ea, 7u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3]; r4_ = q_[4]; r5_ = q_[5]; r6_ = q_[6];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3]; r4_ = t_[4]; r5_ = t_[5]; r6_ = t_[6];)
#define STM8(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_) STM_(c, ea, 8u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_; q_[4] = r4_; q_[5] = r5_; q_[6] = r6_; q_[7] = r7_;, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_)
#define LDM8(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_) LDM_(c, ea, 8u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3]; r4_ = q_[4]; r5_ = q_[5]; r6_ = q_[6]; r7_ = q_[7];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3]; r4_ = t_[4]; r5_ = t_[5]; r6_ = t_[6]; r7_ = t_[7];)
#define STM9(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_) STM_(c, ea, 9u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_; q_[4] = r4_; q_[5] = r5_; q_[6] = r6_; q_[7] = r7_; q_[8] = r8_;, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_)
#define LDM9(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_) LDM_(c, ea, 9u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3]; r4_ = q_[4]; r5_ = q_[5]; r6_ = q_[6]; r7_ = q_[7]; r8_ = q_[8];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3]; r4_ = t_[4]; r5_ = t_[5]; r6_ = t_[6]; r7_ = t_[7]; r8_ = t_[8];)
#define STM10(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_) STM_(c, ea, 10u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_; q_[4] = r4_; q_[5] = r5_; q_[6] = r6_; q_[7] = r7_; q_[8] = r8_; q_[9] = r9_;, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_)
#define LDM10(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_) LDM_(c, ea, 10u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3]; r4_ = q_[4]; r5_ = q_[5]; r6_ = q_[6]; r7_ = q_[7]; r8_ = q_[8]; r9_ = q_[9];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3]; r4_ = t_[4]; r5_ = t_[5]; r6_ = t_[6]; r7_ = t_[7]; r8_ = t_[8]; r9_ = t_[9];)
#define STM11(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_) STM_(c, ea, 11u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_; q_[4] = r4_; q_[5] = r5_; q_[6] = r6_; q_[7] = r7_; q_[8] = r8_; q_[9] = r9_; q_[10] = r10_;, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_)
#define LDM11(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_) LDM_(c, ea, 11u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3]; r4_ = q_[4]; r5_ = q_[5]; r6_ = q_[6]; r7_ = q_[7]; r8_ = q_[8]; r9_ = q_[9]; r10_ = q_[10];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3]; r4_ = t_[4]; r5_ = t_[5]; r6_ = t_[6]; r7_ = t_[7]; r8_ = t_[8]; r9_ = t_[9]; r10_ = t_[10];)
#define STM12(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_) STM_(c, ea, 12u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_; q_[4] = r4_; q_[5] = r5_; q_[6] = r6_; q_[7] = r7_; q_[8] = r8_; q_[9] = r9_; q_[10] = r10_; q_[11] = r11_;, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_)
#define LDM12(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_) LDM_(c, ea, 12u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3]; r4_ = q_[4]; r5_ = q_[5]; r6_ = q_[6]; r7_ = q_[7]; r8_ = q_[8]; r9_ = q_[9]; r10_ = q_[10]; r11_ = q_[11];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3]; r4_ = t_[4]; r5_ = t_[5]; r6_ = t_[6]; r7_ = t_[7]; r8_ = t_[8]; r9_ = t_[9]; r10_ = t_[10]; r11_ = t_[11];)
#define STM13(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_, r12_) STM_(c, ea, 13u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_; q_[4] = r4_; q_[5] = r5_; q_[6] = r6_; q_[7] = r7_; q_[8] = r8_; q_[9] = r9_; q_[10] = r10_; q_[11] = r11_; q_[12] = r12_;, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_, r12_)
#define LDM13(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_, r12_) LDM_(c, ea, 13u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3]; r4_ = q_[4]; r5_ = q_[5]; r6_ = q_[6]; r7_ = q_[7]; r8_ = q_[8]; r9_ = q_[9]; r10_ = q_[10]; r11_ = q_[11]; r12_ = q_[12];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3]; r4_ = t_[4]; r5_ = t_[5]; r6_ = t_[6]; r7_ = t_[7]; r8_ = t_[8]; r9_ = t_[9]; r10_ = t_[10]; r11_ = t_[11]; r12_ = t_[12];)
#define STM14(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_, r12_, r13_) STM_(c, ea, 14u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_; q_[4] = r4_; q_[5] = r5_; q_[6] = r6_; q_[7] = r7_; q_[8] = r8_; q_[9] = r9_; q_[10] = r10_; q_[11] = r11_; q_[12] = r12_; q_[13] = r13_;, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_, r12_, r13_)
#define LDM14(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_, r12_, r13_) LDM_(c, ea, 14u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3]; r4_ = q_[4]; r5_ = q_[5]; r6_ = q_[6]; r7_ = q_[7]; r8_ = q_[8]; r9_ = q_[9]; r10_ = q_[10]; r11_ = q_[11]; r12_ = q_[12]; r13_ = q_[13];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3]; r4_ = t_[4]; r5_ = t_[5]; r6_ = t_[6]; r7_ = t_[7]; r8_ = t_[8]; r9_ = t_[9]; r10_ = t_[10]; r11_ = t_[11]; r12_ = t_[12]; r13_ = t_[13];)
#define STM15(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_, r12_, r13_, r14_) STM_(c, ea, 15u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_; q_[4] = r4_; q_[5] = r5_; q_[6] = r6_; q_[7] = r7_; q_[8] = r8_; q_[9] = r9_; q_[10] = r10_; q_[11] = r11_; q_[12] = r12_; q_[13] = r13_; q_[14] = r14_;, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_, r12_, r13_, r14_)
#define LDM15(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_, r12_, r13_, r14_) LDM_(c, ea, 15u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3]; r4_ = q_[4]; r5_ = q_[5]; r6_ = q_[6]; r7_ = q_[7]; r8_ = q_[8]; r9_ = q_[9]; r10_ = q_[10]; r11_ = q_[11]; r12_ = q_[12]; r13_ = q_[13]; r14_ = q_[14];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3]; r4_ = t_[4]; r5_ = t_[5]; r6_ = t_[6]; r7_ = t_[7]; r8_ = t_[8]; r9_ = t_[9]; r10_ = t_[10]; r11_ = t_[11]; r12_ = t_[12]; r13_ = t_[13]; r14_ = t_[14];)
#define STM16(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_, r12_, r13_, r14_, r15_) STM_(c, ea, 16u, q_[0] = r0_; q_[1] = r1_; q_[2] = r2_; q_[3] = r3_; q_[4] = r4_; q_[5] = r5_; q_[6] = r6_; q_[7] = r7_; q_[8] = r8_; q_[9] = r9_; q_[10] = r10_; q_[11] = r11_; q_[12] = r12_; q_[13] = r13_; q_[14] = r14_; q_[15] = r15_;, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_, r12_, r13_, r14_, r15_)
#define LDM16(c, ea, r0_, r1_, r2_, r3_, r4_, r5_, r6_, r7_, r8_, r9_, r10_, r11_, r12_, r13_, r14_, r15_) LDM_(c, ea, 16u, r0_ = q_[0]; r1_ = q_[1]; r2_ = q_[2]; r3_ = q_[3]; r4_ = q_[4]; r5_ = q_[5]; r6_ = q_[6]; r7_ = q_[7]; r8_ = q_[8]; r9_ = q_[9]; r10_ = q_[10]; r11_ = q_[11]; r12_ = q_[12]; r13_ = q_[13]; r14_ = q_[14]; r15_ = q_[15];, r0_ = t_[0]; r1_ = t_[1]; r2_ = t_[2]; r3_ = t_[3]; r4_ = t_[4]; r5_ = t_[5]; r6_ = t_[6]; r7_ = t_[7]; r8_ = t_[8]; r9_ = t_[9]; r10_ = t_[10]; r11_ = t_[11]; r12_ = t_[12]; r13_ = t_[13]; r14_ = t_[14]; r15_ = t_[15];)

/* ---- flags ----
 * (a subtraction's V as N with the signed comparison: N != V, which is what code asks for, is then just that) */
#define FAST_nz(r)                           \
    do {                                     \
        const uint32_t n_ = (r);             \
        fn = n_ >> 31, fz = n_ == 0;         \
    } while (0)
#define FAST_sub_flags(a, b)                                               \
    ({                                                                     \
        const uint32_t x_ = (a), y_ = (b), s_ = x_ - y_;                   \
        fn = s_ >> 31, fz = x_ == y_, fc = x_ >= y_;                       \
        fv = fn ^ (uint32_t)((int32_t)x_ < (int32_t)y_);                   \
        s_;                                                                \
    })
#define FAST_add_flags(a, b)                                               \
    ({                                                                     \
        const uint32_t x_ = (a), y_ = (b), s_ = x_ + y_;                   \
        fn = s_ >> 31, fz = s_ == 0, fc = s_ < x_;                         \
        fv = ((~(x_ ^ y_)) & (x_ ^ s_)) >> 31;                             \
        s_;                                                                \
    })
#define FAST_adc_flags(a, b, k)                                            \
    ({                                                                     \
        const uint32_t x_ = (a), y_ = (b);                                 \
        const uint64_t w_ = (uint64_t)x_ + y_ + (k);                       \
        const uint32_t s_ = (uint32_t)w_;                                  \
        fn = s_ >> 31, fz = s_ == 0, fc = (uint32_t)(w_ >> 32);            \
        fv = ((~(x_ ^ y_)) & (x_ ^ s_)) >> 31;                             \
        s_;                                                                \
    })
#define FAST_sbc_flags(a, b, k)                                            \
    ({                                                                     \
        const uint32_t x_ = (a), y_ = (b), u_ = (k) ^ 1u, s_ = x_ - y_ - u_; \
        fn = s_ >> 31, fz = s_ == 0, fc = (uint64_t)x_ >= (uint64_t)y_ + u_; \
        fv = ((x_ ^ y_) & (x_ ^ s_)) >> 31;                                \
        s_;                                                                \
    })

#endif
