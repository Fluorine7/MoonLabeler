// SPDX-License-Identifier: GPL-3.0-or-later
// A 3x3x3 extremum must also be an extremum on each of the three axes.
// Keep ties. Visit surviving columns in order, then the short scalar tail.
// The original scalar test still checks every candidate and all 26 neighbors.
class MoonSiftCandidates
{
    typedef MoonDifference::Row<float> Row;
    const Row curr, prev, next;
    const int end, stride;
    const float threshold;
    int col;
    uint64_t bits = 0;

#if defined(__aarch64__)
    static float32x4_t load(Row row, int x)
    {
        return vsubq_f32(vld1q_f32(row.b+x), vld1q_f32(row.a+x));
    }
    uint32x4_t test(int x) const
    {
        const auto val = load(curr,x), left = load(curr,x-1), right = load(curr,x+1);
        const auto p = load(prev,x), n = load(next,x);
        const auto up = load(curr,x-stride), down = load(curr,x+stride);
        const auto hi = vmaxq_f32(vmaxq_f32(left,right), vmaxq_f32(p,n));
        const auto lo = vminq_f32(vminq_f32(left,right), vminq_f32(p,n));
        return vorrq_u32(vandq_u32(vcgtq_f32(val,vdupq_n_f32(threshold)),
                                   vcgeq_f32(val,vmaxq_f32(hi,vmaxq_f32(up,down)))),
                         vandq_u32(vcltq_f32(val,vdupq_n_f32(-threshold)),
                                   vcleq_f32(val,vminq_f32(lo,vminq_f32(up,down)))));
    }
    uint64_t mask(int x) const
    {
        // Narrow 16 comparisons to one bit per nibble on little-endian ARM64.
        const auto a = vmovn_high_u32(vmovn_u32(test(x)),test(x+4));
        const auto b = vmovn_high_u32(vmovn_u32(test(x+8)),test(x+12));
        const auto lanes = vmovn_high_u16(vmovn_u16(a),b);
        const auto packed = vshrn_n_u16(vreinterpretq_u16_u8(lanes),4);
        return vget_lane_u64(vreinterpret_u64_u8(packed),0) & 0x1111111111111111ULL;
    }
    int first() const { return __builtin_ctzll(bits) >> 2; }
#elif defined(__SSE2__) || defined(_M_X64)
    static __m128 load(Row row, int x)
    {
        return _mm_sub_ps(_mm_loadu_ps(row.b+x), _mm_loadu_ps(row.a+x));
    }
    unsigned test(int x) const
    {
        const auto val = load(curr,x), left = load(curr,x-1), right = load(curr,x+1);
        const auto p = load(prev,x), n = load(next,x);
        const auto up = load(curr,x-stride), down = load(curr,x+stride);
        const auto hi = _mm_max_ps(_mm_max_ps(left,right), _mm_max_ps(p,n));
        const auto lo = _mm_min_ps(_mm_min_ps(left,right), _mm_min_ps(p,n));
        return _mm_movemask_ps(_mm_or_ps(
            _mm_and_ps(_mm_cmpgt_ps(val,_mm_set1_ps(threshold)),
                       _mm_cmpge_ps(val,_mm_max_ps(hi,_mm_max_ps(up,down)))),
            _mm_and_ps(_mm_cmplt_ps(val,_mm_set1_ps(-threshold)),
                       _mm_cmple_ps(val,_mm_min_ps(lo,_mm_min_ps(up,down))))));
    }
    unsigned mask(int x) const
    {
        return test(x) | (test(x+4)<<4) | (test(x+8)<<8) | (test(x+12)<<12);
    }
    int first() const
    {
#ifdef _MSC_VER
        unsigned long bit;
        _BitScanForward(&bit, static_cast<unsigned long>(bits));
        return int(bit);
#else
        return __builtin_ctz(unsigned(bits));
#endif
    }
#endif

public:
    MoonSiftCandidates(Row current, Row below, Row above, int start, int stop, int step, int t)
        : curr(current), prev(below), next(above), end(stop), stride(step), threshold(float(t)), col(start) {}

    bool advance(int& c)
    {
#if defined(__aarch64__) || defined(__SSE2__) || defined(_M_X64)
        while (!bits && col <= end-16) {
            bits = mask(col);
            col += 16;
        }
        if (bits) {
            c = col-16 + first();
            bits &= bits-1;
            return true;
        }
#endif
        c = col++;
        return c < end;
    }
};
