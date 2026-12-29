#include "../r1_continuation_slice.h"
#include "../r1_chimera.h"
#include <cstdio>
#include <memory>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

void r1_chimera_widen(const uint8_t*, uint32_t, uint32_t*, uint32_t&, uint32_t&) noexcept;

/* This is the extension boundary, not an alternative to the renderer callback.
 * Do not consult the recorded success flag to decide whether to try the path. */
static bool candidate(const R1Anchor& prev, const R1Slice& s)
{
    const auto& d = s.event.draw;
    return prev.valid && d.valid && prev.word.packet && prev.word.packet == d.word.packet &&
           prev.word.noninc && d.word.noninc && d.word.ordinal == prev.word.ordinal + 1 &&
           prev.end == s.event.first && prev.seq == s.seq && prev.generation == d.generation &&
           s.primitive == 5 && !s.event.flushed && !s.staged &&
           !memcmp(&prev.key, &d.key, sizeof d.key) && r1_slice_guard(&s) &&
           ((d.key.dma >> 4) & 15) == 1 && !(d.key.restart_on && d.key.restart <= 65535) &&
           s.count && s.count <= 256 && !(s.count & 15) && s.bytes == 2 * s.count;
}

struct Trial {
    uint32_t indices[256], low, high, next;
};

static bool try_extension(const R1Anchor& prev, const R1Slice& s, Trial& scratch)
{
    if (!candidate(prev, s)) return false;
    scratch.low = s.lo;
    scratch.high = s.hi;
    r1_chimera_widen(s.input, s.count, scratch.indices, scratch.low, scratch.high);
    if (!r1_slice_range(&s, scratch.low, scratch.high)) return false;
    scratch.next = s.cursor + s.count;
    return true;
}

static bool parity(const R1Slice& s, unsigned& kernels)
{
    if (!s.count || s.count > 256 || s.attributes > 16 ||
        s.event.draw.end != s.event.first + s.count) return false;
    if (!s.event.attempted) return !s.event.extended && !s.bytes;
    if (!r1_slice_guard(&s) || !s.bytes)
        return !s.bytes && !s.event.extended && !s.decoded;

    const auto& key = s.event.draw.key;
    const unsigned width = ((key.dma >> 4) & 15) == 1 ? 2 : 4;
    if (s.bytes != width * s.count) return false;
    const bool restart = key.restart_on && (width == 4 || key.restart <= 65535);
    uint32_t lo = s.lo, hi = s.hi, reference[256], actual[256];
    bool hit = false;
    for (unsigned i = 0; i < s.count; ++i) {
        uint32_t v = 0;
        for (unsigned j = 0; j < width; ++j) v = (v << 8) | s.input[i*width+j];
        if (restart && v == key.restart) { hit = true; break; }
        reference[i] = v;
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    if (hit != bool(s.restart_hit) || !hit != bool(s.decoded)) return false;
    uint32_t low = s.lo, high = s.hi;
    if (r1_chimera_decode(s.input, s.count, width == 2, restart, actual, &low, &high)) {
        if (hit || low != lo || high != hi || memcmp(actual, reference, s.count * 4)) return false;
        ++kernels;
    }
    const bool accepted = !hit && r1_slice_range(&s, lo, hi);
    return accepted == bool(s.event.extended) && s.post_lo == (accepted ? lo : s.lo) &&
           s.post_hi == (accepted ? hi : s.hi) && (!accepted || s.seq == s.post_seq);
}

struct Histogram {
    unsigned skipped{}, epoch{}, closed{}, invalid{}, cursor{}, capacity{}, barrier{}, fp{};
    unsigned table{}, parity_miss{}, last{}, missing{}, restart{}, range{}, accepted{};
    unsigned be16{}, be32{}, unchanged{}, spans[5]{};

    // First failed gate, epoch first. Only parity-checked extensions have usable post bounds.
    void add(const R1Slice& s)
    {
        const auto& k = s.event.draw.key;
        if (!s.event.attempted) ++skipped;
        else if (k.epoch != s.epoch) ++epoch;
        else if (!s.open) ++closed;
        else if (!s.event.draw.valid) ++invalid;
        else if (s.ib_end != s.cursor) ++cursor;
        else if (s.cursor > s.capacity || s.count > s.capacity - s.cursor) ++capacity;
        else if (k.barrier != s.barrier) ++barrier;
        else if (k.fp != s.fp) ++fp;
        else if (!s.table_ok) ++table;
        else if (!s.parity_ok) ++parity_miss;
        else if (!s.last_record) ++last;
        else if (!s.bytes) ++missing;
        else {
            if (s.bytes == 2 * s.count) ++be16;
            else ++be32;
            if (s.restart_hit) ++restart;
            else if (!s.event.extended) ++range;
            else {
                ++accepted;
                unchanged += s.lo == s.post_lo && s.hi == s.post_hi;
                const auto width = s.post_hi - s.post_lo + 1;
                ++spans[width <= 256 ? 0 : width <= 1024 ? 1 : width <= 4096 ? 2 : width <= 16384 ? 3 : 4];
            }
        }
    }

    bool report(unsigned count, unsigned inputs) const
    {
        const unsigned guards = epoch + closed + invalid + cursor + capacity + barrier + fp + table + parity_miss + last;
        if (skipped + guards + missing + inputs != count || be16 + be32 != inputs ||
            restart + range + accepted != inputs ||
            spans[0] + spans[1] + spans[2] + spans[3] + spans[4] != accepted) return false;
        std::printf("capture-only first-failure: not_attempted=%u guard_reject=%u no_input_after_guard=%u "
                    "restart=%u range_reject=%u extended=%u\n", skipped, guards, missing, restart, range, accepted);
        std::printf("guards: epoch=%u closed=%u invalid=%u cursor=%u capacity=%u barrier=%u fp=%u "
                    "table=%u parity=%u last=%u\n", epoch, closed, invalid, cursor, capacity, barrier, fp,
                    table, parity_miss, last);
        std::printf("captured_indices: BE16=%u BE32=%u absent=%u\n", be16, be32, count - inputs);
        std::printf("extended merged vertex span: 1-256=%u 257-1024=%u 1025-4096=%u 4097-16384=%u "
                    "16385+=%u unchanged=%u expanded=%u\n", spans[0], spans[1], spans[2], spans[3], spans[4],
                    unchanged, accepted - unchanged);
        return true;
    }
};

static int replay(FILE* f, bool guarded = false, bool histogram = false);

static int fixture()
{
    R1Slice s{};
    s.open = s.table_ok = s.parity_ok = s.last_record = 1;
    s.event.attempted = s.event.extended = s.event.draw.valid = 1;
    s.event.draw.end = s.count = s.capacity = 16;
    s.decoded = 1;
    s.lo = s.post_lo = 0;
    s.hi = 1;
    s.input[63] = s.post_hi = 7;
    s.bytes = 64;
    s.attributes = 1;
    s.stride[0] = s.size[0] = 4;
    s.limit = 64;
    unsigned kernels = 0;
    if (!parity(s, kernels) || !kernels) return 1;
    Histogram bins{};
    bins.add(s);
    auto mismatch = s;
    mismatch.epoch++;
    mismatch.open = mismatch.bytes = mismatch.decoded = mismatch.event.extended = 0;
    bins.add(mismatch);
    if (bins.epoch != 1 || bins.closed || bins.accepted != 1 || bins.spans[0] != 1 || bins.be32 != 1) return 28;
    R1Slice test = s;
    test.event.draw.word = {7, 1, 1};
    test.event.draw.key.dma = 16;
    test.event.draw.key.epoch = test.epoch = 55;
    test.primitive = 5;
    test.input[31] = 7;
    test.bytes = 32;
    R1Anchor prev = test.event.draw;
    prev.word.ordinal = 0;
    prev.end = 0;
    if (!candidate(prev, test)) return 15;
    ++test.epoch;
    if (candidate(prev, test)) return 16;
    --test.epoch;
    ++prev.generation;
    if (candidate(prev, test)) return 17;
    --prev.generation;
    test.event.draw.word.packet++;
    if (candidate(prev, test)) return 18;
    test.event.draw.word.packet--;
    for (unsigned i = 0; i < 7; ++i) {
        auto miss = test;
        switch (i) {
        case 0: miss.staged = 1; break;
        case 1: miss.event.draw.key.restart_on = 1; break;
        case 2: miss.capacity--; break;
        case 3: miss.event.flushed = 1; break;
        case 4: miss.event.draw.word.ordinal++; break;
        case 5: miss.parity_ok = 0; break;
        case 6: miss.event.draw.key.offset++; break;
        }
        if (candidate(prev, miss)) return 26;
    }
    if (IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)) {
        Trial scratch{};
        if (!try_extension(prev, test, scratch) || scratch.indices[15] != 7 || scratch.next != 16) return 19;
        test.input[31] = 6;
        if (!try_extension(prev, test, scratch) || scratch.indices[15] != 6 || scratch.high != 6) return 20;
        test.input[31] = 8;
        scratch.next = 99;
        if (try_extension(prev, test, scratch) || scratch.next != 99) return 21;
    }
    FILE* tmp = nullptr;
    if (tmpfile_s(&tmp)) return 7;
    std::unique_ptr<FILE, decltype(&fclose)> file(tmp, fclose);
    if (!r1_slice_write(tmp, &s, 1, 5)) return 8;
    rewind(tmp);
    if (replay(tmp)) return 9;
    s.input[63] = 8;
    if (parity(s, kernels)) return 2;
    rewind(tmp);
    if (!r1_slice_write(tmp, &s, 1, 5)) return 13;
    rewind(tmp);
    if (replay(tmp) != 11) return 14;
    s.event.extended = 0;
    s.post_hi = s.hi;
    if (!parity(s, kernels)) return 3;
    bins.add(s);
    if (bins.range != 1) return 29;
    s.event.draw.key.dma = 16;
    s.bytes = 32;
    s.input[31] = 8;
    s.event.draw.key.restart_on = 1;
    s.event.draw.key.restart = 8;
    s.restart_hit = 1;
    s.decoded = 0;
    if (!parity(s, kernels)) return 4;
    bins.add(s);
    if (bins.restart != 1 || bins.be16 != 1) return 30;
    s.parity_ok = 0;
    if (parity(s, kernels)) return 5;
    s.bytes = 0;
    s.restart_hit = 0;
    return parity(s, kernels) ? 0 : 6;
}

static int replay(FILE* f, bool guarded, bool histogram)
{
    R1SliceHeader h{};
    if (!f || fread(&h, sizeof h, 1, f) != 1 || h.version != R1_SLICE_VERSION ||
        h.stride != sizeof(R1Slice) || !h.count || h.count > R1_SLICE_LIMIT) return 10;
    R1Continuations p{};
    Histogram bins{};
    unsigned kernels = 0, inputs = 0, hits = 0, rejected_epoch = 0;
    if (guarded && !IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)) return 22;
    for (unsigned i = 0; i < h.count; ++i) {
        R1Slice s{};
        if (fread(&s, sizeof s, 1, f) != 1) return 11;
        Trial scratch;
        const bool fast = guarded && try_extension(p.previous, s, scratch);
        if (!parity(s, kernels)) {
            std::fprintf(stderr, "mismatch at callback %u\n", i);
            return 11;
        }
        if (fast) {
            if (!s.event.extended || s.post_gen != s.event.draw.generation ||
                s.post_lo != scratch.low || s.post_hi != scratch.high ||
                scratch.next != s.ib_end + s.count) return 23;
            for (unsigned j = 0; j < s.count; ++j)
                if (scratch.indices[j] != ((uint32_t(s.input[2*j]) << 8) | s.input[2*j+1])) return 24;
            ++hits;
        } else if (s.event.attempted && s.epoch != s.event.draw.key.epoch) {
            ++rejected_epoch;
        }
        inputs += s.bytes != 0;
        if (histogram) bins.add(s);
        const auto eligible = p.counts.eligible;
        r1_cont_finish(&p, &s.event, s.post_gen, s.post_seq);
        if (fast && p.counts.eligible != eligible + 1) return 27;
    }
    if (fgetc(f) != EOF || ferror(f) || (!inputs && !histogram)) return 12;
    if (histogram && (!bins.report(h.count, inputs) || bins.accepted != p.counts.success ||
                      bins.skipped != h.count - p.counts.attempts)) return 31;
    if (guarded) {
        std::printf("guarded=%u fallback=%u epochRejects=%u\n", hits, h.count - hits, rejected_epoch);
        if (!hits || hits > p.counts.eligible) return 25;
    }
    std::printf("window=%u callbacks=%u inputs=%u kernelChecks=%u eligible=%llu cross=%llu failures=%llu\n",
                h.window, h.count, inputs, kernels, (unsigned long long)p.counts.eligible,
                (unsigned long long)p.counts.cross, (unsigned long long)p.counts.failures);
    return 0;
}

int replay_continuation(const char* path, bool guarded, bool histogram)
{
    if (!path) return fixture();
    FILE* input = nullptr;
    if (fopen_s(&input, path, "rb")) return 10;
    std::unique_ptr<FILE, decltype(&fclose)> file(input, fclose);
    return replay(input, guarded, histogram);
}
