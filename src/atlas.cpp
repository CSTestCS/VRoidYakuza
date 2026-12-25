// Packs every avatar texture into one atlas and encodes it as DXT1 / DXT5 DDS.
#include "convert.h"
#include <algorithm>
#include <array>
#include <atomic>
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
                stb_compress_dxt_block(&o[at + ((size_t)y * bw + x) * bs], b, alpha, STB_DXT_HIGHQUAL);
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

// Gives fully transparent pixels the colour of the nearest visible ones, so that no foreign colour shows along cut edges.
static void bleed(std::vector<u8>& px, int n) {
    std::vector<std::vector<u8>> L; const std::vector<u8>* a = &px;
    for (int s = n / 2; s >= 1; s /= 2) { std::vector<u8> q((size_t)s * s * 4);
        for (int y = 0; y < s; y++) for (int x = 0; x < s; x++) { u32 c[3] = {}, W = 0; for (int k = 0; k < 4; k++) { const u8* p = &(*a)[((size_t)(y * 2 + k / 2) * s * 2 + x * 2 + k % 2) * 4]; for (int e = 0; e < 3; e++) c[e] += p[e] * p[3]; W += p[3]; }
            if (W) { u8* o = &q[((size_t)y * s + x) * 4]; for (int e = 0; e < 3; e++) o[e] = (u8)((c[e] + W / 2) / W); o[3] = (u8)((W + 3) / 4); } }
        L.push_back(std::move(q)); a = &L.back(); }
    auto fill = [](std::vector<u8>& d, int s, const std::vector<u8>& c, bool mark) { for (int y = 0; y < s; y++) for (int x = 0; x < s; x++) { u8* o = &d[((size_t)y * s + x) * 4]; if (o[3]) continue; const u8* p = &c[((size_t)(y / 2) * (s / 2) + x / 2) * 4]; memcpy(o, p, 3); if (mark) o[3] = p[3]; } };
    for (int i = (int)L.size() - 2; i >= 0; i--) fill(L[i], n >> (i + 1), L[i + 1], true);
    if (!L.empty()) fill(px, n, L[0], false);
}

// Lowest and highest alpha over every texel a triangle touches, including those reached by filtering.
static void alphaRange(const Image& I, const float (*uv)[2], float cut, float solid, int& lo, int& hi) {
    float x[3], y[3]; for (int k = 0; k < 3; k++) { x[k] = uv[k][0] * I.w - .5f; y[k] = uv[k][1] * I.h - .5f; }
    int x0 = std::max(0, (int)std::floor(std::min({x[0], x[1], x[2]}))), x1 = std::min(I.w - 1, (int)std::ceil(std::max({x[0], x[1], x[2]}))), y0 = std::max(0, (int)std::floor(std::min({y[0], y[1], y[2]}))), y1 = std::min(I.h - 1, (int)std::ceil(std::max({y[0], y[1], y[2]})));
    x0 = std::min(x0, I.w - 1); y0 = std::min(y0, I.h - 1); x1 = std::max(x1, x0); y1 = std::max(y1, y0);
    float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]), g[3][3]; bool flat = std::fabs(area) < 1e-3f;
    if (!flat) for (int k = 0; k < 3; k++) { int m = (k + 1) % 3; float nx = y[k] - y[m], ny = x[m] - x[k], l = std::sqrt(nx * nx + ny * ny) * (area < 0 ? -1 : 1); g[k][0] = nx / l; g[k][1] = ny / l; g[k][2] = -(g[k][0] * x[k] + g[k][1] * y[k]) + (std::fabs(nx) + std::fabs(ny)) / std::fabs(l) * .75f; }
    for (int b = y0; b <= y1; b++) for (int a = x0; a <= x1; a++) { if (!flat && (g[0][0] * a + g[0][1] * b + g[0][2] < 0 || g[1][0] * a + g[1][1] * b + g[1][2] < 0 || g[2][0] * a + g[2][1] * b + g[2][2] < 0)) continue;
        int v = I.px[((size_t)b * I.w + a) * 4 + 3]; lo = std::min(lo, v); hi = std::max(hi, v); if (lo < solid && hi >= cut) return; }
}

struct Cell { int img, mode; float col[4], cut; int X0 = 1 << 30, Y0 = 1 << 30, X1 = -1, Y1 = -1; int x = 0, y = 0, w = 0, h = 0; };   // X0..Y1: used texels
constexpr int PAD = 8;

// Places all cells into an n x n square at one scale (skyline packing).
static bool place(std::vector<Cell>& cells, int n, float k) {
    std::vector<int> order; for (size_t i = 0; i < cells.size(); i++) { Cell& c = cells[i]; c.w = std::max(4, (int)((c.X1 - c.X0) * k + .01f)); c.h = std::max(4, (int)((c.Y1 - c.Y0) * k + .01f)); order.push_back((int)i); }
    std::sort(order.begin(), order.end(), [&](int a, int b) { return std::max(cells[a].h, cells[a].w) != std::max(cells[b].h, cells[b].w) ? std::max(cells[a].h, cells[a].w) > std::max(cells[b].h, cells[b].w) : a < b; });
    struct Seg { int x, y, w; }; std::vector<Seg> sky{{0, 0, n}};
    for (int i : order) { Cell& c = cells[i]; int w = c.w + 2 * PAD, h = c.h + 2 * PAD, best = 1 << 30, bs = -1;
        for (size_t s = 0; s < sky.size(); s++) { if (sky[s].x + w > n) break; int y = 0, left = w; for (size_t t = s; left > 0; t++) { y = std::max(y, sky[t].y); left -= sky[t].w; } if (y + h <= n && y < best) { best = y; bs = (int)s; } }
        if (bs < 0) return false; int x = sky[bs].x; c.x = x + PAD; c.y = best + PAD; std::vector<Seg> q;
        for (auto& s : sky) { if (s.x < x) { q.push_back(s); continue; } if (s.x == x) q.push_back({x, best + h, w}); int e = s.x + s.w; if (e > x + w) { int b = std::max(s.x, x + w); q.push_back({b, s.y, e - b}); } }
        sky.swap(q); }
    return true;
}

// Copies the used part of each texture into its place. Cut-outs become clean one-pixel edges exactly along the cutoff.
static void paint(std::vector<u8>& px, int S, const std::vector<Cell>& cells, const std::vector<Image>& images, bool alpha) {
    std::atomic<int> next{0}; std::vector<std::pair<int, int>> jobs; for (size_t i = 0; i < cells.size(); i++) for (int y = -PAD; y < cells[i].h + PAD; y += 32) jobs.push_back({(int)i, y});
    auto work = [&] { for (int j; (j = next++) < (int)jobs.size();) { const Cell& c = cells[jobs[j].first]; for (int y = jobs[j].second; y < std::min(c.h + PAD, jobs[j].second + 32); y++) for (int x = -PAD; x < c.w + PAD; x++) {
        float r[4] = {255, 255, 255, 255};
        if (c.img >= 0) { const Image& I = images[c.img]; int cx = std::min(c.w - 1, std::max(0, x)), cy = std::min(c.h - 1, std::max(0, y)); double sx = (c.X1 - c.X0) / (double)c.w, sy = (c.Y1 - c.Y0) / (double)c.h, ax = c.X0 + cx * sx, bx = ax + sx, ay = c.Y0 + cy * sy, by = ay + sy;
            double s[4] = {}, q[3] = {}, W = 0;
            for (int b = (int)ay; b < by - 1e-6 && b < I.h; b++) for (int a = (int)ax; a < bx - 1e-6 && a < I.w; a++) { double w = (std::min(bx, a + 1.) - std::max(ax, (double)a)) * (std::min(by, b + 1.) - std::max(ay, (double)b)); const u8* p = &I.px[((size_t)b * I.w + a) * 4]; double A = c.mode ? p[3] : 255; for (int e = 0; e < 3; e++) { s[e] += w * p[e] * A; q[e] += w * p[e]; } s[3] += w * A; W += w; }
            if (W > 0) { for (int e = 0; e < 3; e++) r[e] = (float)(s[3] > 0 ? s[e] / s[3] : q[e] / W); r[3] = (float)(s[3] / W); }
            if (alpha && c.mode == 1) { int in = 0; const int N = 4; auto at = [&](int a, int b) { return (float)I.px[((size_t)std::min(I.h - 1, std::max(0, b)) * I.w + std::min(I.w - 1, std::max(0, a))) * 4 + 3]; };
                for (int v = 0; v < N; v++) for (int u = 0; u < N; u++) { float fx = (float)(ax + (u + .5) / N * sx - .5), fy = (float)(ay + (v + .5) / N * sy - .5); int a = (int)std::floor(fx), b = (int)std::floor(fy); fx -= a; fy -= b; in += (at(a, b) * (1 - fx) + at(a + 1, b) * fx) * (1 - fy) + (at(a, b + 1) * (1 - fx) + at(a + 1, b + 1) * fx) * fy >= c.cut * 255; }
                r[3] = in * 255.f / (N * N); } }
        u8* d = &px[((size_t)(c.y + y) * S + c.x + x) * 4]; for (int e = 0; e < 3; e++) d[e] = (u8)std::min(255.f, r[e] * c.col[e] + .5f); d[3] = (u8)std::min(255.f, r[3] * (c.mode == 1 ? 1 : c.col[3]) + .5f);
    } } };
    std::vector<std::thread> th; for (unsigned t = 1; t < std::min(8u, std::max(1u, std::thread::hardware_concurrency())); t++) th.emplace_back(work); work(); for (auto& t : th) t.join();
}

Prepared prepareAvatar(const Bytes& vrm, const Options& opt) {
    Prepared P; P.opt = opt; P.av = loadVrm(vrm); Avatar& A = P.av;
    // Per triangle: remove texture repeats, decide solid / see-through / invisible.
    struct T { ATri t; float uv[3][2]; int kind, cell; };
    std::vector<T> ts; ts.reserve(A.tris.size()); std::vector<Cell> cells[2]; std::map<std::array<int, 8>, int> ids;      // solid and see-through surfaces have a texture each
    for (auto& t : A.tris) {
        T q; q.t = t; auto& m = A.mats[t.mat]; float mu = 1e9f, mv = 1e9f;
        for (int k = 0; k < 3; k++) { auto& a = A.verts[t.i[k]]; q.uv[k][0] = std::isfinite(a.u) ? a.u : 0; q.uv[k][1] = std::isfinite(a.v) ? a.v : 0; mu = std::min(mu, q.uv[k][0]); mv = std::min(mv, q.uv[k][1]); }
        float su = std::floor(mu + 1e-4f), sv = std::floor(mv + 1e-4f);
        for (auto& p : q.uv) { p[0] = std::min(1.f, std::max(0.f, p[0] - su)); p[1] = std::min(1.f, std::max(0.f, p[1] - sv)); }
        q.kind = 0;
        if (m.mode && m.image >= 0) { float cut = m.mode == 1 ? m.cutoff * 255 : 4, solid = m.mode == 1 ? m.cutoff * 255 : 245, f = m.mode == 1 ? 1 : std::max(1e-3f, m.col[3]); int lo = 255, hi = 0;
            alphaRange(A.images[m.image], q.uv, cut / f, solid / f, lo, hi); if (hi * f < cut) q.kind = 2; else if (lo * f < solid) q.kind = 1;
        } else if (m.mode == 2 && m.col[3] < .95f) q.kind = m.col[3] < .02f ? 2 : 1;
        if (q.kind == 2) continue;
        auto n = [](float v) { return (int)std::lround(std::min(4.f, std::max(-4.f, v)) * 255); }; std::array<int, 8> key{q.kind, m.image, m.mode, n(m.col[0]), n(m.col[1]), n(m.col[2]), n(m.col[3]), m.mode == 1 ? n(m.cutoff) : 0}; auto& list = cells[q.kind];
        auto it = ids.find(key); if (it == ids.end()) { it = ids.emplace(key, (int)list.size()).first; Cell c; c.img = m.image; c.mode = m.mode; c.cut = m.cutoff; memcpy(c.col, m.col, 16); list.push_back(c); }
        q.cell = it->second; Cell& c = list[q.cell]; int iw = c.img < 0 ? 16 : A.images[c.img].w, ih = c.img < 0 ? 16 : A.images[c.img].h;
        // Whole texels plus a small border, so that an unscaled texture is copied exactly.
        for (auto& p : q.uv) { c.X0 = std::min(c.X0, std::max(0, (int)(p[0] * iw) - 1)); c.X1 = std::max(c.X1, std::min(iw, (int)(p[0] * iw) + 2)); c.Y0 = std::min(c.Y0, std::max(0, (int)(p[1] * ih) - 1)); c.Y1 = std::max(c.Y1, std::min(ih, (int)(p[1] * ih) + 2)); }
        ts.push_back(q);
    }
    if (ts.empty()) fail("Every part of the avatar is transparent.");
    int size[2];
    for (int e = 0; e < 2; e++) { auto& C = cells[e]; int S = C.empty() ? 16 : 512; float k = 1;
        if (!C.empty()) { while (S < opt.texSize && !place(C, S, 1)) S *= 2;
            if (!place(C, S, 1)) { float a = 0, b = 1; for (int i = 0; i < 14; i++) { k = (a + b) / 2; (place(C, S, k) ? a : b) = k; } k = a; if (!place(C, S, k)) fail("The avatar uses too many textures."); }
            logf("%s textures: %zu packed at %.0f%% into %dx%d", e ? "see-through" : "solid", C.size(), k * 100, S, S); }
        std::vector<u8> px((size_t)S * S * 4); paint(px, S, C, A.images, e); bleed(px, S); size[e] = S; (e ? P.atlas.alpha : P.atlas.opaque) = encodeDds(std::move(px), S, e); }
    // Vertices with atlas coordinates; double-sided surfaces get a mirrored back face.
    std::map<std::tuple<u32, int, int, bool>, u32> vm; auto& O = P.mesh;
    std::stable_sort(ts.begin(), ts.end(), [&](const T& a, const T& b) { return a.kind != b.kind ? a.kind < b.kind : a.kind && A.mats[a.t.mat].queue < A.mats[b.t.mat].queue; });
    for (auto& q : ts) { Cell& c = cells[q.kind][q.cell]; float S = (float)size[q.kind], iw = c.img < 0 ? 16 : A.images[c.img].w, ih = c.img < 0 ? 16 : A.images[c.img].h;
        for (int side = 0; side < (A.mats[q.t.mat].twoSided ? 2 : 1); side++) { OutTri t;
            for (int j = 0; j < 3; j++) { float u = (c.x + (q.uv[j][0] * iw - c.X0) / (c.X1 - c.X0) * c.w) / S, v = (c.y + (q.uv[j][1] * ih - c.Y0) / (c.Y1 - c.Y0) * c.h) / S;
                if (c.img < 0) { u = (c.x + c.w * .5f) / S; v = (c.y + c.h * .5f) / S; }
                auto key = std::make_tuple(q.t.i[j], (int)std::lround(u * 262144), (int)std::lround(v * 262144), side == 1); auto it = vm.find(key);
                if (it == vm.end()) { it = vm.emplace(key, (u32)O.verts.size()).first; O.verts.push_back({q.t.i[j], u, v, side == 1}); }
                t.v[side ? 2 - j : j] = it->second; }
            (q.kind ? O.alpha : O.opaque).push_back(t); } }
    for (auto& I : A.images) { I.px.clear(); I.px.shrink_to_fit(); }
    return P;
}
