// Shared small helpers: math, byte access, logging.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t; using u64 = uint64_t;
using Bytes = std::vector<u8>;

void logf(const char* fmt, ...);            // provided by the host (DLL or test tool)
[[noreturn]] inline void fail(const std::string& m) { throw std::runtime_error(m); }

struct V3 {
    float x = 0, y = 0, z = 0;
    V3 operator+(V3 o) const { return {x + o.x, y + o.y, z + o.z}; }
    V3 operator-(V3 o) const { return {x - o.x, y - o.y, z - o.z}; }
    V3 operator*(float s) const { return {x * s, y * s, z * s}; }
};
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float len(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 norm(V3 a) { float l = len(a); return l > 1e-9f ? a * (1 / l) : V3{0, 1, 0}; }

// 3x3 matrix, stored as columns.
struct M3 {
    V3 c[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    V3 operator*(V3 v) const { return c[0] * v.x + c[1] * v.y + c[2] * v.z; }
    M3 operator*(const M3& o) const { M3 r; for (int i = 0; i < 3; i++) r.c[i] = *this * o.c[i]; return r; }
    M3 transposed() const { M3 r; r.c[0] = {c[0].x, c[1].x, c[2].x}; r.c[1] = {c[0].y, c[1].y, c[2].y}; r.c[2] = {c[0].z, c[1].z, c[2].z}; return r; }
    M3 inverse() const {
        float d = dot(c[0], cross(c[1], c[2]));
        if (std::fabs(d) < 1e-12f) return {};
        M3 t; t.c[0] = cross(c[1], c[2]) * (1 / d); t.c[1] = cross(c[2], c[0]) * (1 / d); t.c[2] = cross(c[0], c[1]) * (1 / d);
        return t.transposed();
    }
};
struct Xf { M3 m; V3 t; V3 operator*(V3 p) const { return m * p + t; } Xf operator*(const Xf& o) const { return {m * o.m, m * o.t + t}; } };

inline M3 quatM(float x, float y, float z, float w) {
    M3 r;
    r.c[0] = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)};
    r.c[1] = {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)};
    r.c[2] = {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)};
    return r;
}
// Smallest rotation taking direction a onto direction b.
inline M3 rotBetween(V3 a, V3 b) {
    a = norm(a); b = norm(b);
    float d = dot(a, b);
    if (d > 0.999999f) return {};
    V3 ax = cross(a, b);
    if (d < -0.99999f) { ax = norm(cross(a, std::fabs(a.x) < 0.9f ? V3{1, 0, 0} : V3{0, 1, 0})); return quatM(ax.x, ax.y, ax.z, 0); }
    float w = 1 + d, n = 1 / std::sqrt(dot(ax, ax) + w * w);
    return quatM(ax.x * n, ax.y * n, ax.z * n, w * n);
}

inline float halfToFloat(u16 h) {
    int e = (h >> 10) & 31, m = h & 1023; float s = (h & 0x8000) ? -1.f : 1.f;
    if (e == 0) return s * std::ldexp((float)m, -24);
    if (e == 31) return s * 65504.f;
    return s * std::ldexp((float)(m + 1024), e - 25);
}
inline u16 floatToHalf(float f) {
    u16 s = std::signbit(f) ? 0x8000 : 0; f = std::fabs(f);
    if (!(f < 65504.f)) return s | 0x7BFF;
    if (f < std::ldexp(1.f, -24)) return s;
    int e; std::frexp(f, &e); e -= 1;
    if (e < -14) return s | (u16)std::lround(std::ldexp(f, 24));
    int m = (int)std::lround(std::ldexp(f, 10 - e));
    return s | (u16)(((e + 15) << 10) + (m - 1024));
}

// Bounds-checked, endian-aware view of a byte buffer.
struct View {
    Bytes& d; bool be;
    void chk(size_t o, size_t n) const { if (o > d.size() || n > d.size() - o) fail("unexpected end of file"); }
    u16 r16(size_t o) const { chk(o, 2); return be ? (d[o] << 8 | d[o + 1]) : (d[o + 1] << 8 | d[o]); }
    u32 r32(size_t o) const { chk(o, 4); return be ? (u32)d[o] << 24 | d[o + 1] << 16 | d[o + 2] << 8 | d[o + 3] : (u32)d[o + 3] << 24 | d[o + 2] << 16 | d[o + 1] << 8 | d[o]; }
    float rf(size_t o) const { u32 v = r32(o); float f; memcpy(&f, &v, 4); return f; }
    void w16(size_t o, u16 v) { chk(o, 2); d[o + (be ? 1 : 0)] = v & 255; d[o + (be ? 0 : 1)] = v >> 8; }
    void w32(size_t o, u32 v) { chk(o, 4); for (int i = 0; i < 4; i++) d[o + (be ? 3 - i : i)] = v >> (8 * i); }
    void wf(size_t o, float f) { u32 v; memcpy(&v, &f, 4); w32(o, v); }
};
inline std::string lower(std::string s) { for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }
inline bool endsWith(const std::string& s, const char* e) { size_t n = strlen(e); return s.size() >= n && !s.compare(s.size() - n, n, e); }
inline u64 fnv(const void* p, size_t n, u64 h = 1469598103934665603ull) { auto b = (const u8*)p; while (n--) { h ^= *b++; h *= 1099511628211ull; } return h; }
