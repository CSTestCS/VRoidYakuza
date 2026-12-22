// Packs every avatar texture into one atlas and encodes it as DXT1 / DXT5 DDS.
#include "convert.h"
#include <algorithm>
#include <map>
#include <thread>
#include <tuple>
#define STB_DXT_IMPLEMENTATION
#include "../third_party/stb/stb_dxt.h"

static Bytes encodeDds(std::vector<u8> px, int n, bool alpha) {
    Bytes o(128); View v{o, false}; int levels = 0; for (int s = n; s; s >>= 1) levels++;
    memcpy(&o[0], "DDS ", 4); v.w32(4, 124); v.w32(8, 0xA1007); v.w32(12, n); v.w32(16, n); v.w32(20, n * n / (alpha ? 1 : 2)); v.w32(28, levels);
    v.w32(76, 32); v.w32(80, 4); memcpy(&o[84], alpha ? "DXT5" : "DXT1", 4); v.w32(108, 0x401008);
    { u8 a[64] = {}, b[16]; stb_compress_dxt_block(b, a, 0, 0); }                // initialise tables before threading
    for (int s = n; s; s >>= 1) {
        int bw = std::max(1, s / 4), bs = alpha ? 16 : 8; size_t at = o.size(); o.resize(at + (size_t)bw * bw * bs);
        auto rows = [&](int y0, int y1) {
            for (int y = y0; y < y1; y++) for (int x = 0; x < bw; x++) {
                u8 b[64]; for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) memcpy(b + (j * 4 + i) * 4, &px[((size_t)std::min(s - 1, y * 4 + j) * s + std::min(s - 1, x * 4 + i)) * 4], 4);
                if (!alpha) for (int i = 0; i < 16; i++) b[i * 4 + 3] = 255;
                stb_compress_dxt_block(&o[at + ((size_t)y * bw + x) * bs], b, alpha, STB_DXT_NORMAL);
            }
        };
        int nt = bw < 64 ? 1 : (int)std::min(8u, std::max(1u, std::thread::hardware_concurrency())); std::vector<std::thread> th;
        for (int t = 1; t < nt; t++) th.emplace_back(rows, bw * t / nt, bw * (t + 1) / nt);
        rows(0, bw / nt); for (auto& t : th) t.join();
        if (s > 1) { int h = s / 2; std::vector<u8> q((size_t)h * h * 4);
            for (int y = 0; y < h; y++) for (int x = 0; x < h; x++) { const u8* a = &px[((size_t)y * 2 * s + x * 2) * 4]; int w[4] = {a[3], a[7], a[s * 4 + 3], a[s * 4 + 7]}, W = w[0] + w[1] + w[2] + w[3];
                for (int c = 0; c < 3; c++) { int p[4] = {a[c], a[4 + c], a[s * 4 + c], a[s * 4 + 4 + c]}; q[((size_t)y * h + x) * 4 + c] = W ? (p[0] * w[0] + p[1] * w[1] + p[2] * w[2] + p[3] * w[3] + W / 2) / W : (p[0] + p[1] + p[2] + p[3] + 2) / 4; }
                q[((size_t)y * h + x) * 4 + 3] = (W + 2) / 4; }
            px.swap(q); }
    }
    return o;
}

Prepared prepareAvatar(const Bytes& vrm, const Options& opt) {
    Prepared P; P.opt = opt; P.av = loadVrm(vrm); Avatar& A = P.av;
    // One atlas cell per distinct image + tint.
    struct Cell { int img; float col[4]; float u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f; int x = 0, y = 0, w = 0, h = 0; };
    std::vector<Cell> cells; std::vector<int> cellOf; std::map<std::tuple<int, int, int, int>, int> ids;
    for (auto& m : A.mats) {
        auto k = std::make_tuple(m.image, (int)std::lround(m.col[0] * 255), (int)std::lround(m.col[1] * 255), (int)std::lround(m.col[2] * 255));
        auto it = ids.find(k); if (it == ids.end()) { it = ids.emplace(k, (int)cells.size()).first; Cell c; c.img = m.image; memcpy(c.col, m.col, 16); cells.push_back(c); }
        cellOf.push_back(it->second);
    }
    // Per triangle: remove texture repeats, decide opaque / see-through / invisible.
    struct T { ATri t; float uv[3][2]; int kind; };
    std::vector<T> ts; ts.reserve(A.tris.size());
    for (auto& t : A.tris) {
        T q; q.t = t; auto& m = A.mats[t.mat]; Cell& c = cells[cellOf[t.mat]]; float mu = 1e9f, mv = 1e9f;
        for (int k = 0; k < 3; k++) { auto& a = A.verts[t.i[k]]; q.uv[k][0] = std::isfinite(a.u) ? a.u : 0; q.uv[k][1] = std::isfinite(a.v) ? a.v : 0; mu = std::min(mu, q.uv[k][0]); mv = std::min(mv, q.uv[k][1]); }
        float su = std::floor(mu + 1e-4f), sv = std::floor(mv + 1e-4f);
        for (auto& p : q.uv) { p[0] = std::min(1.f, std::max(0.f, p[0] - su)); p[1] = std::min(1.f, std::max(0.f, p[1] - sv)); }
        q.kind = 0;
        if (m.mode && m.image >= 0) {
            auto& I = A.images[m.image]; int lo = 255, hi = 0; const int G = 8;
            for (int i = 0; i <= G; i++) for (int j = 0; i + j <= G; j++) { float a = i / (float)G, b = j / (float)G, d = 1 - a - b;
                int x = std::min(I.w - 1, (int)((q.uv[0][0] * a + q.uv[1][0] * b + q.uv[2][0] * d) * I.w)), y = std::min(I.h - 1, (int)((q.uv[0][1] * a + q.uv[1][1] * b + q.uv[2][1] * d) * I.h));
                int al = I.px[((size_t)y * I.w + x) * 4 + 3]; lo = std::min(lo, al); hi = std::max(hi, al); }
            float cut = m.mode == 1 ? m.cutoff * 255 : 4, solid = m.mode == 1 ? m.cutoff * 255 : 245;
            if (hi * m.col[3] < cut) q.kind = 2; else if (lo * m.col[3] < solid) q.kind = 1;
        } else if (m.mode == 2 && m.col[3] < .95f) q.kind = m.col[3] < .02f ? 2 : 1;
        if (q.kind == 2) continue;
        for (auto& p : q.uv) { c.u0 = std::min(c.u0, p[0]); c.u1 = std::max(c.u1, p[0]); c.v0 = std::min(c.v0, p[1]); c.v1 = std::max(c.v1, p[1]); }
        ts.push_back(q);
    }
    if (ts.empty()) fail("Every part of the avatar is transparent.");
    // Shelf packing at the largest scale that fits.
    const int S = opt.texSize, PAD = 8; std::vector<int> order; for (size_t i = 0; i < cells.size(); i++) if (cells[i].u1 >= cells[i].u0) order.push_back((int)i);
    auto fit = [&](float k) {
        for (int i : order) { Cell& c = cells[i]; int iw = c.img < 0 ? 16 : A.images[c.img].w, ih = c.img < 0 ? 16 : A.images[c.img].h;
            c.w = std::max(4, (int)((c.u1 - c.u0) * iw * k)); c.h = std::max(4, (int)((c.v1 - c.v0) * ih * k)); }
        std::sort(order.begin(), order.end(), [&](int a, int b) { return cells[a].h > cells[b].h; });
        int x = 0, y = 0, row = 0;
        for (int i : order) { Cell& c = cells[i]; int w = c.w + 2 * PAD, h = c.h + 2 * PAD; if (w > S) return false; if (x + w > S) { x = 0; y += row; row = 0; } if (y + h > S) return false; c.x = x + PAD; c.y = y + PAD; x += w; row = std::max(row, h); }
        return true;
    };
    float k = 1; if (!fit(1)) { float a = 0, b = 1; for (int i = 0; i < 14; i++) { k = (a + b) / 2; (fit(k) ? a : b) = k; } k = a; if (!fit(k)) fail("The avatar uses too many textures."); }
    logf("texture atlas: %zu textures packed at %.0f%% into %dx%d", order.size(), k * 100, S, S);
    std::vector<u8> px((size_t)S * S * 4);
    for (int i : order) { Cell& c = cells[i];
        for (int y = -PAD; y < c.h + PAD; y++) for (int x = -PAD; x < c.w + PAD; x++) {
            float r[4] = {255, 255, 255, 255};
            if (c.img >= 0) { auto& I = A.images[c.img]; int cx = std::min(c.w - 1, std::max(0, x)), cy = std::min(c.h - 1, std::max(0, y));
                float X0 = (c.u0 + (c.u1 - c.u0) * cx / c.w) * I.w, X1 = (c.u0 + (c.u1 - c.u0) * (cx + 1) / c.w) * I.w, Y0 = (c.v0 + (c.v1 - c.v0) * cy / c.h) * I.h, Y1 = (c.v0 + (c.v1 - c.v0) * (cy + 1) / c.h) * I.h;
                int x0 = std::min(I.w - 1, (int)X0), x1 = std::max(x0 + 1, std::min(I.w, (int)std::ceil(X1 - .01f))), y0 = std::min(I.h - 1, (int)Y0), y1 = std::max(y0 + 1, std::min(I.h, (int)std::ceil(Y1 - .01f)));
                float s[4] = {}, q[3] = {}; int n = 0;
                for (int b = y0; b < y1; b++) for (int a = x0; a < x1; a++) { const u8* p = &I.px[((size_t)b * I.w + a) * 4]; for (int e = 0; e < 3; e++) { s[e] += p[e] * p[3]; q[e] += p[e]; } s[3] += p[3]; n++; }
                for (int e = 0; e < 3; e++) r[e] = s[3] > 0 ? s[e] / s[3] : q[e] / n; r[3] = s[3] / n; }
            u8* d = &px[((size_t)(c.y + y) * S + c.x + x) * 4]; for (int e = 0; e < 4; e++) d[e] = (u8)std::min(255.f, r[e] * c.col[e] + .5f);
        } }
    // Vertices with atlas coordinates; double-sided surfaces get a mirrored back face.
    std::map<std::tuple<u32, int, int, bool>, u32> vm; auto& O = P.mesh;
    std::stable_sort(ts.begin(), ts.end(), [&](const T& a, const T& b) { return a.kind != b.kind ? a.kind < b.kind : a.kind && A.mats[a.t.mat].queue < A.mats[b.t.mat].queue; });
    for (auto& q : ts) { Cell& c = cells[cellOf[q.t.mat]];
        for (int side = 0; side < (A.mats[q.t.mat].twoSided ? 2 : 1); side++) { OutTri t;
            for (int j = 0; j < 3; j++) { float u = (c.x + (q.uv[j][0] - c.u0) / std::max(1e-6f, c.u1 - c.u0) * c.w) / S, v = (c.y + (q.uv[j][1] - c.v0) / std::max(1e-6f, c.v1 - c.v0) * c.h) / S;
                if (c.img < 0) { u = (c.x + c.w * .5f) / S; v = (c.y + c.h * .5f) / S; }
                auto key = std::make_tuple(q.t.i[j], (int)std::lround(u * 65536), (int)std::lround(v * 65536), side == 1); auto it = vm.find(key);
                if (it == vm.end()) { it = vm.emplace(key, (u32)O.verts.size()).first; O.verts.push_back({q.t.i[j], u, v, side == 1}); }
                t.v[side ? 2 - j : j] = it->second; }
            (q.kind ? O.alpha : O.opaque).push_back(t); } }
    P.atlas.alpha = encodeDds(px, S, true); P.atlas.opaque = encodeDds(std::move(px), S, false);
    for (auto& I : A.images) { I.px.clear(); I.px.shrink_to_fit(); }
    return P;
}
