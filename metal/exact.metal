#include <metal_stdlib>
using namespace metal;

struct Q8Block {
    half scale;
    packed_char4 codes[8];
};

struct HeadInput {
    char4 codes[8][64];
    float scales[64];
};

static_assert(sizeof(Q8Block) == 34, "GGUF Q8_0 block size");
static_assert(sizeof(HeadInput) <= 16384, "Head scratch size");

inline float max_step(float a, ushort stride) {
    const float b = simd_shuffle_down(a, stride);
    return a > b ? a : b;
}

kernel void prepare_input(device const float *input [[buffer(0)]],
                          device HeadInput &x [[buffer(1)]],
                          uint tid [[thread_position_in_grid]],
                          ushort lane [[thread_index_in_simdgroup]]) {
    const uint block = tid >> 5;
    const float v = input[tid];
    float peak = max_step(fabs(v), 8);
    peak = max_step(peak, 16);
    peak = max_step(peak, 4);
    peak = max_step(peak, 2);
    peak = max_step(peak, 1);
    peak = simd_broadcast(peak, 0);
    if (lane == 0)
        x.scales[block] = peak * as_type<float>(0x3c010204u);

    const float inverse = peak > 0.0f ? 127.0f / peak : 0.0f;
    const float scaled = v * inverse;
    const float q = scaled < 0x1p31f ? clamp(rint(scaled), -127.0f, 127.0f) : -127.0f;
    const char4 codes = char4(q, simd_shuffle_down(q, 1), simd_shuffle_down(q, 2), simd_shuffle_down(q, 3));
    if ((lane & 3) == 0)
        x.codes[lane >> 2][block] = codes;
}

kernel void project(device const uchar *weights [[buffer(0)]],
                    device const HeadInput &x [[buffer(1)]],
                    device float *output [[buffer(2)]],
                    constant uint &K [[buffer(3)]],
                    constant uint &rows [[buffer(4)]],
                    uint tid [[thread_position_in_grid]],
                    ushort lane [[thread_index_in_simdgroup]]) {
    const uint row = tid >> 5;
    if (row >= rows)
        return;
    device const Q8Block *w = reinterpret_cast<device const Q8Block *>(weights) + row * (K >> 5);
    float acc = 0.0f;
    for (uint base = 0; base < 64; base += 32) {
        const uint b = base + lane;
        int4 sums = 0;
        #pragma unroll
        for (uint i = 0; i < 8; ++i)
            sums += int4(char4(w[b].codes[i])) * int4(x.codes[i][b]);
        const float total = float((sums.x + sums.y) + (sums.z + sums.w));
        const float scale = float(w[b].scale) * x.scales[b];
        acc = fma(total, scale, acc);
        #pragma unroll
        for (ushort offset = 4; offset < 32; offset += 4)
            acc = fma(simd_shuffle_down(total, offset), simd_shuffle_down(scale, offset), acc);
    }
    const float pair = acc + simd_shuffle_down(acc, 1);
    const float value = (pair + simd_shuffle_down(pair, 2)) + 0.0f;
    if (lane == 0)
        output[row] = as_type<uint>(value) == 0x7fc00000u ? as_type<float>(0xffc00000u) : value;
}
