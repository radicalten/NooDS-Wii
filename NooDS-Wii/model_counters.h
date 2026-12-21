#ifndef MODEL_COUNTERS_H
#define MODEL_COUNTERS_H

// Bench builds for the cache-model Dolphin only (MODEL_COUNTERS=1): reads the cache-miss
// counters that build exposes as SPRs 896 and up. A real Wii has no such SPRs.
#ifndef NOODS_MODEL_COUNTERS
#define NOODS_MODEL_COUNTERS 0
#endif

#if NOODS_MODEL_COUNTERS
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace ModelCounters {

constexpr unsigned COUNT = 16;

// Buckets the model keeps totals for. EVERYTHING is all that was counted since boot.
enum : uint32_t { OUTSIDE = 0, SINGLE_CPU = 1, NDS_CPU = 4, SINGLE_TASK = 64, NDS_TASK = 256, EVERYTHING = 512 };

struct Snapshot {
    uint32_t value[COUNT];
};
struct Totals {
    uint64_t value[COUNT];
};

#define NOODS_MODEL_EACH(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15)

// Everything counted since boot (low words), unless select() chose otherwise.
static inline void read(Snapshot &s)
{
#define NOODS_MODEL_READ(n) __asm__ volatile("mfspr %0, 896 + " #n : "=r"(s.value[n]));
    NOODS_MODEL_EACH(NOODS_MODEL_READ)
#undef NOODS_MODEL_READ
}

// Everything counted since the last call goes to this bucket. The model keeps the totals,
// so a bucket change costs two instructions and the run stays close to a build without it.
static inline void attribute(uint32_t bucket)
{
    __asm__ volatile("mtspr 897, %0" : : "r"(bucket));
}

// SPR 898 chooses what 896-911 read: a bucket, with bit 31 set for the high words. Only those
// sixteen are free: 912 and up are the CPU's own (GQRs, HID2, ...).
static inline void select(uint32_t bucket)
{
    __asm__ volatile("mtspr 898, %0" : : "r"(bucket));
}

static inline Totals totals(uint32_t bucket)
{
    Snapshot low, high;
    select(bucket);
    read(low);
    select(bucket | 0x80000000u);
    read(high);
    select(EVERYTHING);
    Totals t;
    for (unsigned i = 0; i < COUNT; i++)
        t.value[i] = ((uint64_t)high.value[i] << 32) | low.value[i];
    return t;
}
#undef NOODS_MODEL_EACH

// Asks the model for its miss-by-address histogram since the last call, tagged with a frame.
static inline void dumpHistogram(uint32_t frame)
{
    __asm__ volatile("mtspr 896, %0" : : "r"(frame));
}

// Names a block of memory in the log (MODEL_REGION lines), so the data misses of a run can be
// put to what they hit. With a caller, the name is filled in from the caller's function.
void noteRegion(const char *name, const void *start, size_t size, const void *caller = nullptr);
void printRegions(FILE *f);

static inline void print(FILE *f, const char *label, const Totals &totals)
{
    fprintf(f, "%s", label);
    for (unsigned i = 0; i < COUNT; i++)
        fprintf(f, " %llu", (unsigned long long)totals.value[i]);
    fprintf(f, "\n");
}

} // namespace ModelCounters
#endif

#endif // MODEL_COUNTERS_H
