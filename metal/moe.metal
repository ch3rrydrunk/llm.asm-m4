#include <metal_stdlib>
using namespace metal;

struct MoeQ4Block {
    half2 factors;
    uchar2 scales[2];
    uchar2 mins[2];
    uchar2 extra[2];
    uint4 codes[4][2];
};

struct MoeInput {
    uint4 codes[8][8][2];
    int2 sums[8][4];
    float scales[8];
};

static_assert(sizeof(MoeQ4Block) == 144, "GGUF Q4_K block size");
static_assert(sizeof(MoeInput) == 2336, "Compact MoE activation size");

inline int moe_sum(short4 v) {
    const short2 pair = v.xy + v.zw;
    return int(pair.x) + int(pair.y);
}

kernel void expert_gu(device const MoeQ4Block *weights [[buffer(0)]],
                      device const MoeInput *inputs [[buffer(1)]],
                      device const uint *routes [[buffer(2)]],
                      device float *output [[buffer(3)]],
                      uint2 tid [[thread_position_in_grid]],
                      ushort lane [[thread_index_in_simdgroup]]) {
    const uint column = tid.x >> 5;
    const uint expert = routes[tid.y] & 255u;
    const uint row = ((column >> 9) * 256 + expert) * 512 + (column & 511u);
    const uint block = lane >> 2;
    const uint pair = lane & 3;
    device const MoeQ4Block &w = weights[row * 8 + block];
    device const MoeInput &x = inputs[tid.y >> 3];

    short4 lo = 0, hi = 0;
    #pragma unroll
    for (uint chunk = 0; chunk < 2; ++chunk) {
        const uint4 q = w.codes[pair][chunk];
        const uint4 a = x.codes[block][2 * pair][chunk];
        const uint4 b = x.codes[block][2 * pair + 1][chunk];
        #pragma unroll
        for (uint i = 0; i < 4; ++i) {
            lo += short4(as_type<char4>(q[i] & 0x0f0f0f0fu)) * short4(as_type<char4>(a[i]));
            hi += short4(as_type<char4>((q[i] >> 4) & 0x0f0f0f0fu)) * short4(as_type<char4>(b[i]));
        }
    }

    const uint index = pair & 1;
    const int2 s = int2(w.scales[index]);
    const int2 m = int2(w.mins[index]);
    const int2 extra = int2(w.extra[index]);
    const int2 scales = pair < 2 ? s & 63 : ((s >> 2) & 48) | (extra & 15);
    const int2 mins = pair < 2 ? m & 63 : ((m >> 2) & 48) | (extra >> 4);
    const int2 correction = mins * x.sums[block][pair];
    const int weighted = scales.x * moe_sum(lo) + scales.y * moe_sum(hi);
    const float2 totals = float2(quad_sum(int2(weighted, correction.x + correction.y)));
    const float2 factors = float2(w.factors) * x.scales[block];

    float acc = fma(totals.x, factors.x, 0.0f);
    acc = fma(-totals.y, factors.y, acc);
    #pragma unroll
    for (ushort offset = 4; offset < 32; offset += 4) {
        const float2 t = simd_shuffle_down(totals, offset);
        const float2 f = simd_shuffle_down(factors, offset);
        acc = fma(t.x, f.x, acc);
        acc = fma(-t.y, f.y, acc);
    }
    if (lane == 0)
        output[tid.y * 1024 + column] = as_type<uint>(acc) == 0x7fc00000u ? as_type<float>(0xffc00000u) : acc;
}
