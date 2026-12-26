#include "core/mp4.h"

#include <cstring>

namespace {
struct Box {
    const uint8_t* p = nullptr;
    size_t size = 0;
};

uint64_t number(const uint8_t* p, int bytes)
{
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i)
        v = v << 8 | p[i];
    return v;
}

// What the box number `index` of that type has inside.
bool find(const Box& in, const char* type, int index, Box* out)
{
    size_t at = 0;
    while (in.size - at >= 8) {
        const size_t left = in.size - at;
        uint64_t size = number(in.p + at, 4);
        size_t head = 8;
        if (size == 1) {
            if (left < 16)
                return false;
            size = number(in.p + at + 8, 8);
            head = 16;
        } else if (size == 0) {
            size = left;
        }
        if (size < head || size > left)
            return false;
        if (!memcmp(in.p + at + 4, type, 4) && index-- == 0) {
            out->p = in.p + at + head;
            out->size = size_t(size) - head;
            return true;
        }
        at += size_t(size);
    }
    return false;
}
} // namespace

double mp4_sound_delay(const uint8_t* moov, size_t size)
{
    Box all, b, trak;
    all.p = moov;
    all.size = size;
    if (!find(all, "mvhd", 0, &b) || b.size < 24)
        return 0;
    const uint64_t scale = number(b.p + (b.p[0] == 1 ? 20 : 12), 4);
    for (int i = 0; scale && find(all, "trak", i, &trak); ++i) {
        if (!find(trak, "mdia", 0, &b) || !find(b, "hdlr", 0, &b) || b.size < 12 || memcmp(b.p + 8, "soun", 4))
            continue;
        if (!find(trak, "edts", 0, &b) || !find(b, "elst", 0, &b) || b.size < 8)
            return 0;
        const int n = b.p[0] == 1 ? 8 : 4;
        const size_t entry = size_t(n) * 2 + 4;
        double wait = 0;
        // Only the empty edits of the start: their time in the track is -1.
        for (size_t at = 8; b.size - at >= entry && number(b.p + at + n, n) == (n == 8 ? ~0ull : 0xFFFFFFFFull); at += entry)
            wait += double(number(b.p + at, n));
        return wait / double(scale);
    }
    return 0;
}
