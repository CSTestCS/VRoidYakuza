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

// Next smaller mip level; colours are weighted by visibility.
static std::vector<u8> halve(const std::vector<u8>& a, int w, int h, bool keep) {
    int W = std::max(1, w / 2), H = std::max(1, h / 2); std::vector<u8> q((size_t)W * H * 4);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { u32 c[3] = {}, p[3] = {}, V = 0; for (int k = 0; k < 4; k++) { const u8* t = &a[((size_t)std::min(h - 1, y * 2 + k / 2) * w + std::min(w - 1, x * 2 + k % 2)) * 4]; for (int e = 0; e < 3; e++) { c[e] += t[e] * t[3]; p[e] += t[e]; } V += t[3]; }
        u8* o = &q[((size_t)y * W + x) * 4]; for (int e = 0; e < 3; e++) o[e] = (u8)(V ? (c[e] + V / 2) / V : (p[e] + 2) / 4); o[3] = (u8)((V + (keep ? 3 : 2)) / 4); }
    return q;
}
static Bytes encodeDds(std::vector<u8> px, int w, int h, bool alpha) {
    Bytes o(128); View v{o, false}; int levels = 0; for (int s = std::max(w, h); s; s >>= 1) levels++;
    memcpy(&o[0], "DDS ", 4); v.w32(4, 124); v.w32(8, 0xA1007); v.w32(12, h); v.w32(16, w); v.w32(20, w * h / (alpha ? 1 : 2)); v.w32(28, levels);
    v.w32(76, 32); v.w32(80, 4); memcpy(&o[84], alpha ? "DXT5" : "DXT1", 4); v.w32(108, 0x401008);
    { u8 a[64] = {}, b[16]; stb_compress_dxt_block(b, a, 0, 0); }                // initialise tables before threading
    for (int l = 0; l < levels; l++) {
        int bw = std::max(1, w / 4), bh = std::max(1, h / 4), bs = alpha ? 16 : 8; size_t at = o.size(); o.resize(at + (size_t)bw * bh * bs);
        auto rows = [&](int y0, int y1) {
            for (int y = y0; y < y1; y++) for (int x = 0; x < bw; x++) {
                u8 b[64]; for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) memcpy(b + (j * 4 + i) * 4, &px[((size_t)std::min(h - 1, y * 4 + j) * w + std::min(w - 1, x * 4 + i)) * 4], 4);
                if (!alpha) for (int i = 0; i < 16; i++) b[i * 4 + 3] = 255;
                stb_compress_dxt_block(&o[at + ((size_t)y * bw + x) * bs], b, alpha, STB_DXT_HIGHQUAL);
            }
        };
        int nt = bh < 64 ? 1 : (int)std::min(8u, std::max(1u, std::thread::hardware_concurrency())); std::vector<std::thread> th;
        for (int t = 1; t < nt; t++) th.emplace_back(rows, bh * t / nt, bh * (t + 1) / nt);
        rows(0, bh / nt); for (auto& t : th) t.join();
        if (l + 1 < levels) { px = halve(px, w, h, false); w = std::max(1, w / 2); h = std::max(1, h / 2); }
    }
    return o;
}

// Gives fully transparent pixels the colour of the nearest visible ones, so that no foreign colour shows along cut edges.
static void bleed(std::vector<u8>& px, int w, int h) {
    struct Lv { std::vector<u8> p; int w, h; }; std::vector<Lv> L; const std::vector<u8>* a = &px; int W = w, H = h;
    while (W > 1 || H > 1) { auto q = halve(*a, W, H, true); W = std::max(1, W / 2); H = std::max(1, H / 2); L.push_back({std::move(q), W, H}); a = &L.back().p; }
    auto fill = [](std::vector<u8>& d, int w, int h, const Lv& c, bool mark) { for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { u8* o = &d[((size_t)y * w + x) * 4]; if (o[3]) continue; const u8* p = &c.p[((size_t)std::min(c.h - 1, y / 2) * c.w + std::min(c.w - 1, x / 2)) * 4]; memcpy(o, p, 3); if (mark) o[3] = p[3]; } };
    for (int i = (int)L.size() - 2; i >= 0; i--) fill(L[i].p, L[i].w, L[i].h, L[i + 1], true);
    if (!L.empty()) fill(px, w, h, L[0], false);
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

// ---- Cut-outs -----------------------------------------------------------------------------------------------------
// Invisible parts of a surface are removed from the mesh itself, following the outline in the texture. That gives clean
// edges in every lighting and shadow pass of the game, whatever it does with transparency.
struct Piece { u32 v[3]; float uv[3][2]; int kind; };                                              // kind: 0 solid, 1 see-through
struct Cutter {
    Avatar& A; const Image& I; float cut; bool blend; float tol; const std::vector<u8>* soft; std::vector<Piece>& out; std::map<std::tuple<u32, u32, int>, u32>& made;
    float at(int x, int y) const { return I.px[((size_t)std::min(I.h - 1, std::max(0, y)) * I.w + std::min(I.w - 1, std::max(0, x))) * 4 + 3]; }
    float sample(const float* p) const { float x = p[0] * I.w - .5f, y = p[1] * I.h - .5f; int a = (int)std::floor(x), b = (int)std::floor(y); x -= a; y -= b; return (at(a, b) * (1 - x) + at(a + 1, b) * x) * (1 - y) + (at(a, b + 1) * (1 - x) + at(a + 1, b + 1) * x) * y; }
    // A vertex on the edge a-b. Neighbouring triangles get the same one.
    u32 between(u32 a, u32 b, float t) {
        if (a > b) { std::swap(a, b); t = 1 - t; } int q = (int)std::lround(t * 4096); if (q <= 0) return a; if (q >= 4096) return b; auto r = made.emplace(std::make_tuple(a, b, q), (u32)A.verts.size()); if (!r.second) return r.first->second;
        t = q / 4096.f; const AVert x = A.verts[a], y = A.verts[b]; AVert o{}; o.p = x.p * (1 - t) + y.p * t; o.n = norm(x.n * (1 - t) + y.n * t); o.u = x.u + (y.u - x.u) * t; o.v = x.v + (y.v - x.v) * t;
        std::vector<std::pair<float, u16>> w; auto add = [&](u16 b, float k) { if (k <= 0) return; for (auto& e : w) if (e.second == b) { e.first += k; return; } w.push_back({k, b}); };
        for (int k = 0; k < 4; k++) { add(x.b[k], x.w[k] * (1 - t)); add(y.b[k], y.w[k] * t); } std::sort(w.begin(), w.end(), [](auto& p, auto& q) { return p.first != q.first ? p.first > q.first : p.second < q.second; }); if (w.size() > 4) w.resize(4);
        float s = 0; for (auto& e : w) s += e.first; for (size_t k = 0; k < 4; k++) { o.b[k] = k < w.size() ? w[k].second : x.b[0]; o.w[k] = k < w.size() ? w[k].first / s : 0; }
        A.verts.push_back(o); return r.first->second; }
    Piece half(const Piece& p, int a, int b, int keep, float t, u32 m) const { Piece q = p; int gone = keep == a ? b : a; q.v[gone] = m; for (int e = 0; e < 2; e++) q.uv[gone][e] = p.uv[a][e] + (p.uv[b][e] - p.uv[a][e]) * t; return q; }
    void run(const Piece& p, int depth) {
        float x[3], y[3]; for (int k = 0; k < 3; k++) { x[k] = p.uv[k][0] * I.w - .5f; y[k] = p.uv[k][1] * I.h - .5f; }
        float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]), g[3][3]; int lon = 0; float L[3]; for (int k = 0; k < 3; k++) { L[k] = std::hypot(x[(k + 1) % 3] - x[k], y[(k + 1) % 3] - y[k]); if (L[k] > L[lon]) lon = k; }
        auto emit = [&](Piece q, int kind) { q.kind = kind; out.push_back(q); };
        bool tiny = L[lon] < 1.5f || depth > 22 || std::fabs(area) < .02f; float s[3]; int in = 0; for (int k = 0; k < 3; k++) { s[k] = sample(p.uv[k]) - cut; in += s[k] >= 0; }
        if (tiny) { float c[2] = {(p.uv[0][0] + p.uv[1][0] + p.uv[2][0]) / 3, (p.uv[0][1] + p.uv[1][1] + p.uv[2][1]) / 3}; if (soft && sample(c) > 8 && sample(c) < 240 && in < 3) { emit(p, 1); return; } if (in == 3 || (in && sample(c) >= cut)) emit(p, 0); return; }
        for (int k = 0; k < 3; k++) { int m = (k + 1) % 3; float n = L[k] * (area < 0 ? -1 : 1); if (L[k] < 1e-6f) n = 1; g[k][0] = (y[k] - y[m]) / n; g[k][1] = (x[m] - x[k]) / n; g[k][2] = -(g[k][0] * x[k] + g[k][1] * y[k]); }
        // Where does the outline cross the edges?
        int ca = -1, cb = -1, crossings = 0; float ta = 0, tb = 0; for (int k = 0; k < 3; k++) { int m = (k + 1) % 3, n = std::min(4096, std::max(2, (int)std::ceil(L[k] * 1.5f))); float was = s[k], c[2]; for (int i = 1; i <= n; i++) { float t = i / (float)n; for (int e = 0; e < 2; e++) c[e] = p.uv[k][e] + (p.uv[m][e] - p.uv[k][e]) * t; float now = i == n ? s[m] : sample(c) - cut;
                if ((now >= 0) != (was >= 0)) { float u = (i - 1 + was / (was - now)) / n; if (!crossings++) { ca = k; ta = u; } else { cb = k; tb = u; } } was = now; } }
        bool simple = crossings == 2 && ca != cb; float nx = 0, ny = 0, nd = 0, side = 1;
        if (simple) { int a2 = (ca + 1) % 3, b2 = (cb + 1) % 3; float ax = x[ca] + (x[a2] - x[ca]) * ta, ay = y[ca] + (y[a2] - y[ca]) * ta, bx = x[cb] + (x[b2] - x[cb]) * tb, by = y[cb] + (y[b2] - y[cb]) * tb, l = std::hypot(bx - ax, by - ay); if (l < 1e-4f) simple = false; else { nx = (ay - by) / l; ny = (bx - ax) / l; nd = -(nx * ax + ny * ay);
                int far = 0; float best = 0; for (int k = 0; k < 3; k++) { float d = nx * x[k] + ny * y[k] + nd; if (std::fabs(d) > std::fabs(best)) { best = d; far = k; } } side = (best >= 0) == (s[far] >= 0) ? 1.f : -1.f; } }
        // Compare that straight line, or "all one side", with every texel inside.
        bool fits = simple || crossings == 0, anySoft = false, clear = false; int x0 = std::max(0, (int)std::floor(std::min({x[0], x[1], x[2]}))), x1 = std::min(I.w - 1, (int)std::ceil(std::max({x[0], x[1], x[2]}))), y0 = std::max(0, (int)std::floor(std::min({y[0], y[1], y[2]}))), y1 = std::min(I.h - 1, (int)std::ceil(std::max({y[0], y[1], y[2]})));
        for (int b = y0; b <= y1 && (fits || soft); b++) for (int a = x0; a <= x1; a++) { float d0 = g[0][0] * a + g[0][1] * b + g[0][2], d1 = g[1][0] * a + g[1][1] * b + g[1][2], d2 = g[2][0] * a + g[2][1] * b + g[2][2], d = std::min({d0, d1, d2}); if (d < 0) continue;
            float v = at(a, b); if (soft && (*soft)[(size_t)b * I.w + a]) anySoft = true; if (v < 8) clear = true; bool solid = v >= cut; if (simple) { float q = (nx * a + ny * b + nd) * side; if ((q >= 0) != solid && std::fabs(q) > tol) fits = false; } else if (solid != (s[0] >= 0) && d > tol * .5f) fits = false; }
        if (anySoft) { if (!clear || L[lon] < 8) { emit(p, 1); return; } fits = false; }
        if (fits && !simple) { if (s[0] >= 0) emit(p, 0); return; }
        if (fits) { // One corner on one side, two on the other.
            int shared = (cb == (ca + 1) % 3) ? cb : ca, o1 = (shared + 1) % 3, o2 = (shared + 2) % 3;                              // edges ca, cb meet in this corner; edge k runs from corner k to k + 1
            float t1 = ca == shared ? ta : tb, t2 = ca == shared ? tb : ta;                                                      // on edge shared->o1, and on edge o2->shared
            u32 m1 = between(p.v[shared], p.v[o1], t1), m2 = between(p.v[o2], p.v[shared], t2); float u1[2], u2[2]; for (int e = 0; e < 2; e++) { u1[e] = p.uv[shared][e] + (p.uv[o1][e] - p.uv[shared][e]) * t1; u2[e] = p.uv[o2][e] + (p.uv[shared][e] - p.uv[o2][e]) * t2; }
            auto tri = [&](u32 a, const float* ua, u32 b, const float* ub, u32 c, const float* uc) { if (a == b || b == c || a == c) return; Piece q; q.v[0] = a; q.v[1] = b; q.v[2] = c; for (int e = 0; e < 2; e++) { q.uv[0][e] = ua[e]; q.uv[1][e] = ub[e]; q.uv[2][e] = uc[e]; } emit(q, 0); };
            if (s[shared] >= 0) tri(p.v[shared], p.uv[shared], m1, u1, m2, u2); else { tri(m1, u1, p.v[o1], p.uv[o1], p.v[o2], p.uv[o2]); tri(m1, u1, p.v[o2], p.uv[o2], m2, u2); }
            return; }
        int a = lon, b = (lon + 1) % 3; u32 m = between(p.v[a], p.v[b], .5f); if (m == p.v[a] || m == p.v[b]) { if (in >= 2) emit(p, 0); return; } run(half(p, a, b, a, .5f, m), depth + 1); run(half(p, a, b, b, .5f, m), depth + 1);
    }
};
// Truly see-through texels (glass, stockings, fading hair tips), as opposed to the smooth rim of a cut-out.
static std::vector<u8> softMap(const Image& I) {
    const int R = 3; size_t n = (size_t)I.w * I.h; std::vector<u8> lo(n), hi(n), t(n), o(n); auto pass = [&](std::vector<u8>& d, bool mx) { for (int dir = 0; dir < 2; dir++) { t = d; for (int y = 0; y < I.h; y++) for (int x = 0; x < I.w; x++) { u8 v = t[(size_t)y * I.w + x]; for (int k = -R; k <= R; k++) { int a = dir ? x : std::min(I.w - 1, std::max(0, x + k)), b = dir ? std::min(I.h - 1, std::max(0, y + k)) : y; u8 q = t[(size_t)b * I.w + a]; v = mx ? std::max(v, q) : std::min(v, q); } d[(size_t)y * I.w + x] = v; } } };
    for (size_t i = 0; i < n; i++) lo[i] = hi[i] = I.px[i * 4 + 3]; pass(lo, false); pass(hi, true); for (size_t i = 0; i < n; i++) { int a = I.px[i * 4 + 3]; o[i] = a > 24 && a < 230 && !(lo[i] <= 24 && hi[i] >= 230); } return o;
}

struct Cell { int img = -1, mode = 0; float col[4] = {}, cut = .5f; int X0 = 1 << 30, Y0 = 1 << 30, X1 = -1, Y1 = -1; int x = 0, y = 0, w = 0, h = 0; };   // X0..Y1: used texels
constexpr int PAD = 8;

// Places all cells into an n x m rectangle at one scale (skyline packing).
static bool place(std::vector<Cell>& cells, int n, int m, float k) {
    std::vector<int> order; for (size_t i = 0; i < cells.size(); i++) { Cell& c = cells[i]; c.w = std::max(4, (int)((c.X1 - c.X0) * k + .01f)); c.h = std::max(4, (int)((c.Y1 - c.Y0) * k + .01f)); order.push_back((int)i); }
    std::sort(order.begin(), order.end(), [&](int a, int b) { return std::max(cells[a].h, cells[a].w) != std::max(cells[b].h, cells[b].w) ? std::max(cells[a].h, cells[a].w) > std::max(cells[b].h, cells[b].w) : a < b; });
    struct Seg { int x, y, w; }; std::vector<Seg> sky{{0, 0, n}};
    for (int i : order) { Cell& c = cells[i]; int w = c.w + 2 * PAD, h = c.h + 2 * PAD, best = 1 << 30, bs = -1;
        for (size_t s = 0; s < sky.size(); s++) { if (sky[s].x + w > n) break; int y = 0, left = w; for (size_t t = s; left > 0; t++) { y = std::max(y, sky[t].y); left -= sky[t].w; } if (y + h <= m && y < best) { best = y; bs = (int)s; } }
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

Prepared prepareAvatar(const Bytes& vrm, const Options& opt, const std::function<void(Prepared&)>& early) {
    Prepared P; P.opt = opt; P.av = loadVrm(vrm); if (early) early(P); Avatar& A = P.av;
    // Per triangle: remove texture repeats, decide solid / see-through / invisible.
    struct T { ATri t; float uv[3][2]; int kind, cell; };
    std::vector<T> ts; ts.reserve(A.tris.size()); std::vector<Cell> cells[2]; std::map<std::array<int, 8>, int> ids;      // solid and see-through surfaces have a texture each
    std::map<int, std::vector<u8>> softs; size_t before = A.verts.size(), trimmed = 0; std::vector<Piece> pieces;
    for (float tol = .6f;; tol *= 2) { std::map<std::tuple<u32, u32, int>, u32> made; ts.clear(); trimmed = 0;
    for (auto& t : A.tris) {
        T q; q.t = t; auto& m = A.mats[t.mat]; float mu = 1e9f, mv = 1e9f;
        for (int k = 0; k < 3; k++) { auto& a = A.verts[t.i[k]]; q.uv[k][0] = std::isfinite(a.u) ? a.u : 0; q.uv[k][1] = std::isfinite(a.v) ? a.v : 0; mu = std::min(mu, q.uv[k][0]); mv = std::min(mv, q.uv[k][1]); }
        float su = std::floor(mu + 1e-4f), sv = std::floor(mv + 1e-4f);
        for (auto& p : q.uv) { p[0] = std::min(1.f, std::max(0.f, p[0] - su)); p[1] = std::min(1.f, std::max(0.f, p[1] - sv)); }
        q.kind = 0; q.cell = 0; bool faint = m.mode == 2 && m.col[3] < .95f;
        if (m.mode && m.image >= 0) { const Image& I = A.images[m.image]; float cut = m.mode == 1 ? std::min(254.f, std::max(1.f, m.cutoff * 255)) : 128; int lo = 255, hi = 0;
            alphaRange(I, q.uv, faint ? 1e9f : cut, 0, lo, hi); int least = m.mode == 1 ? (int)std::ceil(cut) : 8, most = m.mode == 1 ? (int)std::ceil(cut) : 240;
            if (hi < least || (faint && m.col[3] < .02f)) { trimmed++; continue; }
            if (faint) q.kind = 1; else if (lo < most) { const std::vector<u8>* soft = nullptr; if (m.mode == 2) { auto& f = softs[m.image]; if (f.empty()) f = softMap(I); soft = &f; }
                pieces.clear(); Piece p; for (int k = 0; k < 3; k++) { p.v[k] = t.i[k]; p.uv[k][0] = q.uv[k][0]; p.uv[k][1] = q.uv[k][1]; } p.kind = 0; Cutter{A, I, cut, m.mode == 2, tol, soft, pieces, made}.run(p, 0); trimmed++;
                for (auto& w : pieces) { T n = q; n.kind = w.kind; for (int k = 0; k < 3; k++) n.t.i[k] = w.v[k]; memcpy(n.uv, w.uv, sizeof w.uv); ts.push_back(n); } continue; }
        } else if (faint) { if (m.col[3] < .02f) continue; q.kind = 1; }
        ts.push_back(q);
    }
    // Uncut neighbours get the same extra corners, otherwise pinholes could show between them.
    std::map<std::pair<u32, u32>, std::vector<std::pair<int, u32>>> on; for (auto& e : made) on[{std::get<0>(e.first), std::get<1>(e.first)}].push_back({std::get<2>(e.first), e.second});
    { std::vector<std::pair<std::pair<u32, u32>, std::vector<std::pair<int, u32>>>> work(on.begin(), on.end()); while (!work.empty()) { auto w = work.back(); work.pop_back(); size_t h = w.second.size() / 2; if (w.second.size() < 2) continue; int t = w.second[h].first; u32 m = w.second[h].second;
        for (int side = 0; side < 2; side++) { u32 a = side ? m : w.first.first, b = side ? w.first.second : m; int lo = side ? t : 0, hi = side ? 4096 : t; std::vector<std::pair<int, u32>> sub; for (size_t i = side ? h + 1 : 0; i < (side ? w.second.size() : h); i++) { int q = (int)std::lround((w.second[i].first - lo) * 4096. / (hi - lo)); sub.push_back({a < b ? q : 4096 - q, w.second[i].second}); }
            if (sub.empty()) continue; if (a > b) { std::swap(a, b); std::reverse(sub.begin(), sub.end()); } auto& o = on[{a, b}]; for (auto& x : sub) { bool have = false; for (auto& y : o) have |= y.second == x.second; if (!have) o.push_back(x); } std::sort(o.begin(), o.end()); work.push_back({{a, b}, o}); } } }
    if (!on.empty()) { std::vector<T> todo; todo.swap(ts); size_t budget = todo.size() * 4 + 400000; while (!todo.empty()) { T q = todo.back(); todo.pop_back(); bool split = false;
        for (int k = 0; k < 3 && !split && budget; k++) { int m = (k + 1) % 3, z = (k + 2) % 3; u32 a = q.t.i[k], b = q.t.i[m]; auto e = on.find({std::min(a, b), std::max(a, b)}); if (e == on.end()) continue; auto& L = e->second; auto& p = L[L.size() / 2]; if (p.second == q.t.i[z]) continue;
            float f = p.first / 4096.f; if (a > b) f = 1 - f; float uv[2]; for (int c = 0; c < 2; c++) uv[c] = q.uv[k][c] + (q.uv[m][c] - q.uv[k][c]) * f; T x = q, y = q; x.t.i[m] = p.second; y.t.i[k] = p.second; memcpy(x.uv[m], uv, 8); memcpy(y.uv[k], uv, 8); todo.push_back(x); todo.push_back(y); split = true; budget--; }
        if (!split) ts.push_back(q); } std::reverse(ts.begin(), ts.end()); }
    if (ts.size() < A.tris.size() + 150000 || tol > 8) break; A.verts.resize(before); }
    if (trimmed) logf("cut-outs: %zu triangles cut along their texture, %zu became %zu, %zu vertices added", trimmed, A.tris.size(), ts.size(), A.verts.size() - before);
    for (auto& q : ts) { auto& m = A.mats[q.t.mat];
        auto n = [](float v) { return (int)std::lround(std::min(4.f, std::max(-4.f, v)) * 255); }; std::array<int, 8> key{q.kind, m.image, m.mode, n(m.col[0]), n(m.col[1]), n(m.col[2]), n(m.col[3]), m.mode == 1 ? n(m.cutoff) : 0}; auto& list = cells[q.kind];
        auto it = ids.find(key); if (it == ids.end()) { it = ids.emplace(key, (int)list.size()).first; Cell c; c.img = m.image; c.mode = m.mode; c.cut = m.cutoff; memcpy(c.col, m.col, 16); list.push_back(c); }
        q.cell = it->second; Cell& c = list[q.cell]; int iw = c.img < 0 ? 16 : A.images[c.img].w, ih = c.img < 0 ? 16 : A.images[c.img].h;
        // Whole texels plus a small border, so that an unscaled texture is copied exactly.
        for (auto& p : q.uv) { c.X0 = std::min(c.X0, std::max(0, (int)(p[0] * iw) - 1)); c.X1 = std::max(c.X1, std::min(iw, (int)(p[0] * iw) + 2)); c.Y0 = std::min(c.Y0, std::max(0, (int)(p[1] * ih) - 1)); c.Y1 = std::max(c.Y1, std::min(ih, (int)(p[1] * ih) + 2)); }
    }
    if (ts.empty()) fail("Every part of the avatar is transparent.");
    int size[2][2];
    for (int e = 0; e < 2; e++) { auto& C = cells[e]; int W = C.empty() ? 16 : 512, H = W; float k = 1; const int top = opt.texSize;
        if (!C.empty()) { bool ok; while (!(ok = place(C, W, H, 1))) { if (W == H && (W < top || !e)) H = 2 * W; else if (H > W && W < top) W = H; else break; }      // solid colours take half the memory, so they may be twice as tall
            if (!ok) { float a = 0, b = 1; for (int i = 0; i < 14; i++) { k = (a + b) / 2; (place(C, W, H, k) ? a : b) = k; } k = a; if (!place(C, W, H, k)) fail("The avatar uses too many textures."); }
            logf("%s textures: %zu packed at %.0f%% into %dx%d", e ? "see-through" : "solid", C.size(), k * 100, W, H); }
        std::vector<u8> px((size_t)W * H * 4); paint(px, W, C, A.images, e); bleed(px, W, H); size[e][0] = W; size[e][1] = H; (e ? P.atlas.alpha : P.atlas.opaque) = encodeDds(std::move(px), W, H, e); }
    // Vertices with atlas coordinates; double-sided surfaces get a mirrored back face.
    std::map<std::tuple<u32, int, int, bool>, u32> vm; auto& O = P.mesh;
    std::stable_sort(ts.begin(), ts.end(), [&](const T& a, const T& b) { return a.kind != b.kind ? a.kind < b.kind : a.kind && A.mats[a.t.mat].queue < A.mats[b.t.mat].queue; });
    for (auto& q : ts) { Cell& c = cells[q.kind][q.cell]; float SW = (float)size[q.kind][0], SH = (float)size[q.kind][1], iw = c.img < 0 ? 16 : A.images[c.img].w, ih = c.img < 0 ? 16 : A.images[c.img].h;
        for (int side = 0; side < (A.mats[q.t.mat].twoSided ? 2 : 1); side++) { OutTri t; t.mat = q.t.mat;
            for (int j = 0; j < 3; j++) { float u = (c.x + (q.uv[j][0] * iw - c.X0) / (c.X1 - c.X0) * c.w) / SW, v = (c.y + (q.uv[j][1] * ih - c.Y0) / (c.Y1 - c.Y0) * c.h) / SH;
                if (c.img < 0) { u = (c.x + c.w * .5f) / SW; v = (c.y + c.h * .5f) / SH; }
                auto key = std::make_tuple(q.t.i[j], (int)std::lround(u * 262144), (int)std::lround(v * 262144), side == 1); auto it = vm.find(key);
                if (it == vm.end()) { it = vm.emplace(key, (u32)O.verts.size()).first; O.verts.push_back({q.t.i[j], u, v, side == 1}); }
                t.v[side ? 2 - j : j] = it->second; }
            (q.kind ? O.alpha : O.opaque).push_back(t); } }
    for (auto& I : A.images) { I.px.clear(); I.px.shrink_to_fit(); }
    return P;
}
