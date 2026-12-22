#include "par.h"
#include <algorithm>
#include "../third_party/stb/stb_image.h"

Bytes sllz(const u8* p, size_t n) {
    if (n < 16 || memcmp(p, "SLLZ", 4)) fail("SLLZ: bad magic");
    Bytes hdr(p, p + 16); View h{hdr, p[4] != 0};
    size_t in = h.r16(6), out = 0; u32 total = h.r32(8);
    if (total > (1u << 30)) fail("SLLZ: unreasonable size");
    Bytes d(total);
    auto next = [&]() -> u8 { if (in >= n) fail("SLLZ: truncated"); return p[in++]; };
    if (p[5] == 1) {
        if (!total) return d;
        int left = 8; u8 flag = next();
        while (out < total) {
            bool copy = flag & 0x80; flag <<= 1;
            if (!--left) { flag = next(); left = 8; }
            if (!copy) { d[out++] = next(); continue; }
            u32 c = next(); c |= next() << 8;
            size_t dist = 1 + (c >> 4), cnt = 3 + (c & 15);
            if (dist > out) fail("SLLZ: bad distance");
            while (cnt-- && out < total) { d[out] = d[out - dist]; out++; }
        }
    } else if (p[5] == 2) {
        while (out < total) {
            if (in + 5 > n) fail("SLLZ: truncated");
            u32 cs = p[in] << 16 | p[in + 1] << 8 | p[in + 2]; u32 ds = (p[in + 3] << 8 | p[in + 4]) + 1u;
            bool rawChunk = cs & 0x800000; cs &= 0x7FFFFF;
            if (cs < 5 || in + cs > n || out + ds > total) fail("SLLZ: bad chunk");
            if (rawChunk) { if (cs - 5 < ds) fail("SLLZ: bad chunk"); memcpy(&d[out], p + in + 5, ds); }
            else if (stbi_zlib_decode_buffer((char*)&d[out], (int)ds, (const char*)p + in + 5, (int)cs - 5) != (int)ds) fail("SLLZ: inflate failed");
            in += cs; out += ds;
        }
    } else fail("SLLZ: unknown version");
    return d;
}
bool Par::looksLikePar(const Bytes& b) { return b.size() > 32 && (!memcmp(b.data(), "PARC", 4) || !memcmp(b.data(), "SLLZ", 4)); }

Par::Par(Bytes data) : raw(std::move(data)) {
    if (raw.size() > 16 && !memcmp(raw.data(), "SLLZ", 4)) raw = sllz(raw.data(), raw.size());
    if (raw.size() < 32 || memcmp(raw.data(), "PARC", 4)) fail("not a PAR archive");
    be = raw[5] != 0; View v{raw, be};
    u32 nd = v.r32(16), od = v.r32(20), nf = v.r32(24), of = v.r32(28);
    if (nd > 100000 || nf > 1000000) fail("PAR: bad counts");
    auto name = [&](size_t o) { v.chk(o, 64); auto s = (const char*)&raw[o]; return std::string(s, strnlen(s, 64)); };
    for (u32 i = 0; i < nd; i++) { ParDir d; d.name = name(32 + 64 * i); for (int k = 0; k < 8; k++) d.f[k] = v.r32(od + 32 * i + 4 * k); dirs.push_back(d); }
    for (u32 i = 0; i < nf; i++) {
        size_t o = of + 32ull * i; ParFile f; f.name = name(32 + 64ull * nd + 64ull * i);
        f.compressed = v.r32(o) & 0x80000000u; f.size = v.r32(o + 4); f.stored = v.r32(o + 8);
        f.offset = ((u64)(v.r32(o + 20) & 0xFFFFFF) << 32) | v.r32(o + 12); f.attr = v.r32(o + 16);
        memcpy(f.stamp, &raw[o + 24], 8);
        if (f.offset > raw.size() || f.stored > raw.size() - f.offset) fail("PAR: file outside archive");
        files.push_back(std::move(f));
    }
}
Bytes Par::read(size_t i) const {
    auto& f = files[i];
    if (f.replaced) return f.repl;
    const u8* p = raw.data() + f.offset;
    return f.compressed ? sllz(p, f.stored) : Bytes(p, p + f.stored);
}
int Par::find(const std::string& n) const { auto l = lower(n); for (size_t i = 0; i < files.size(); i++) if (lower(files[i].name) == l) return (int)i; return -1; }
void Par::replace(size_t i, Bytes d) { auto& f = files[i]; f.compressed = false; f.size = f.stored = (u32)d.size(); f.repl = std::move(d); f.replaced = true; }
void Par::add(const std::string& name, Bytes data, int nextTo) {
    ParFile f = files.at(nextTo); f.name = name;
    size_t dir = 0;
    for (size_t i = 0; i < dirs.size(); i++) if ((u32)nextTo >= dirs[i].f[3] && (u32)nextTo < dirs[i].f[3] + dirs[i].f[2]) dir = i;
    u32 at = dirs[dir].f[3], end = at + dirs[dir].f[2];
    while (at < end && lower(files[at].name) < lower(name)) at++;
    for (size_t i = 0; i < dirs.size(); i++) if (i != dir && dirs[i].f[3] >= at && (dirs[i].f[2] || dirs[i].f[3] > at)) dirs[i].f[3]++;
    dirs[dir].f[2]++;
    files.insert(files.begin() + at, f);
    replace(at, std::move(data));
}
Bytes Par::write() const {
    size_t od = 32 + 64 * (dirs.size() + files.size()), of = od + 32 * dirs.size(), pos = (of + 32 * files.size() + 2047) & ~2047ull;
    Bytes o(raw.begin(), raw.begin() + 32); o.resize(pos); View v{o, be};
    v.w32(16, (u32)dirs.size()); v.w32(20, (u32)od); v.w32(24, (u32)files.size()); v.w32(28, (u32)of);
    for (size_t i = 0; i < dirs.size(); i++) { memcpy(&o[32 + 64 * i], dirs[i].name.data(), dirs[i].name.size()); for (int k = 0; k < 8; k++) v.w32(od + 32 * i + 4 * k, dirs[i].f[k]); }
    for (size_t i = 0; i < files.size(); i++) {
        auto& f = files[i]; size_t e = of + 32 * i, at = o.size();
        memcpy(&o[32 + 64 * dirs.size() + 64 * i], f.name.data(), std::min<size_t>(f.name.size(), 63));
        v.w32(e, f.compressed ? 0x80000000u : 0); v.w32(e + 4, f.size); v.w32(e + 8, f.stored); v.w32(e + 12, (u32)at); v.w32(e + 16, f.attr);
        memcpy(&o[e + 24], f.stamp, 8);
        const u8* p = f.replaced ? f.repl.data() : raw.data() + f.offset;
        o.insert(o.end(), p, p + f.stored); o.resize((o.size() + 2047) & ~2047ull);
        if (o.size() > 0xFFFFFFFFull) fail("PAR too large");
    }
    return o;
}
