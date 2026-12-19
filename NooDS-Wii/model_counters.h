#ifndef MODEL_COUNTERS_H
#define MODEL_COUNTERS_H

// Bench builds for the cache-model Dolphin only (MODEL_COUNTERS=1): reads the cache-miss
// counters that build exposes as SPRs 896 and up. A real Wii has no such SPRs.
#ifndef NOODS_MODEL_COUNTERS
#define NOODS_MODEL_COUNTERS 0
#endif

#if NOODS_MODEL_COUNTERS
#include <cstdint>
#include <cstdio>

namespace ModelCounters {

constexpr unsigned COUNT = 16;

struct Snapshot { uint32_t value[COUNT]; };
struct Totals   { uint64_t value[COUNT]; };

#define NOODS_MODEL_READ(n) __asm__ volatile("mfspr %0, 896 + " #n : "=r"(s.value[n]))
static inline void read(Snapshot &s) {
    NOODS_MODEL_READ(0);  NOODS_MODEL_READ(1);  NOODS_MODEL_READ(2);  NOODS_MODEL_READ(3);
    NOODS_MODEL_READ(4);  NOODS_MODEL_READ(5);  NOODS_MODEL_READ(6);  NOODS_MODEL_READ(7);
    NOODS_MODEL_READ(8);  NOODS_MODEL_READ(9);  NOODS_MODEL_READ(10); NOODS_MODEL_READ(11);
    NOODS_MODEL_READ(12); NOODS_MODEL_READ(13); NOODS_MODEL_READ(14); NOODS_MODEL_READ(15);
}
#undef NOODS_MODEL_READ

// Adds what was counted since `last` to `totals`, and moves `last` up to now.
static inline void mark(Totals &totals, Snapshot &last) {
    Snapshot now;
    read(now);
    for (unsigned i = 0; i < COUNT; i++)
        totals.value[i] += (uint32_t)(now.value[i] - last.value[i]);
    last = now;
}

static inline void print(FILE *f, const char *label, const Totals &totals) {
    fprintf(f, "%s", label);
    for (unsigned i = 0; i < COUNT; i++)
        fprintf(f, " %llu", (unsigned long long)totals.value[i]);
    fprintf(f, "\n");
}

} // namespace ModelCounters
#endif

#endif // MODEL_COUNTERS_H
