#pragma once
#include <cstring>
namespace sound {
inline void convert(void *dest, int type, float *src, int n) {
    if (type == 19) {
        memcpy(dest, src, n * sizeof(float));
        return;
    }
    for (int i = 0; i < n; i++) {
        double v = src[i];
        if (type == 20)
            static_cast<double *>(dest)[i] = v;
        else if (type == 16)
            static_cast<short *>(dest)[i] = (short)(v * 32767.);
        else if (type == 17) {
            int x = (int)(v * 8388607.);
            auto d = static_cast<unsigned char *>(dest) + i * 3;
            d[0] = x;
            d[1] = x >> 8;
            d[2] = x >> 16;
        } else {
            constexpr int bits[] = {16, 18, 20, 24};
            int scale = type == 18 ? 2147483647 : (1 << (bits[type - 24] - 1)) - 1;
            static_cast<int *>(dest)[i] = (int)(v * scale);
        }
    }
}
} // namespace sound
