#pragma once
#include <cmath>
#include <algorithm>
#include <chrono>
#include <array>
#include <memory>
#include <string>
#include <cstdint>
using namespace std;
inline double clockSec() {
    return chrono::duration<double>(chrono::steady_clock::now().time_since_epoch()).count();
}
#include <atomic>
#include <thread>
#include <mutex>
#include <fstream>
#include <cstring>

#include <condition_variable>

struct Block {
    double t = 0;
    array<float, 240> x{};
};
template <class T, unsigned N> struct Ring {
    array<T, N> data;
    atomic<unsigned> r{}, w{};
    bool push(const T &v) {
        unsigned i = w;
        if (i - r >= N)
            return false;
        data[i % N] = v;
        w = i + 1;
        return true;
    }
    bool pop(T &v) {
        unsigned i = r;
        if (i == w)
            return false;
        v = data[i % N];
        r = i + 1;
        return true;
    }
};
struct Converter {
    Block b;
    int n = 0;
    double next = 0;
    float prev = 0;
    template <class F> void sample(float value, double t, double rate, F &&emit) {
        if (!next) {
            next = t;
            prev = value;
        }
        while (next <= t) {
            if (!n)
                b.t = next;
            b.x[n++] = value + float(clamp((t - next) * rate, 0., 1.)) * (prev - value);
            if (n == 240) {
                emit(b);
                n = 0;
            }
            next += 1. / 48000;
        }
        prev = value;
    }
};
inline float decode(const unsigned char *p, int bytes, bool fp) {
    if (fp && bytes == 4) {
        float f;
        memcpy(&f, p, 4);
        return isfinite(f) ? f : 0;
    }
    if (bytes == 1)
        return (int(*p) - 128) / 128.f;
    int32_t v = 0;
    memcpy((char *)&v + 4 - bytes, p, bytes);
    return v / 2147483648.f;
}
