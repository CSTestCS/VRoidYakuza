// The list of the avatar's textures that players choose the removable top from.
#include <algorithm>
#include "convert.h"
static void png(Bytes& o, const std::vector<u8>& rgb, int w, int h) {
    static u32 T[256]; if (!T[1]) for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1; T[i] = c; }
    auto be = [](Bytes& b, u32 v) { for (int s = 24; s >= 0; s -= 8) b.push_back((u8)(v >> s)); };
    auto chunk = [&](const char* t, const Bytes& d) { be(o, (u32)d.size()); size_t at = o.size(); o.insert(o.end(), t, t + 4); o.insert(o.end(), d.begin(), d.end()); u32 c = ~0u; for (size_t i = at; i < o.size(); i++) c = T[(c ^ o[i]) & 255] ^ c >> 8; be(o, ~c); };
    const u8 sig[] = {137, 80, 78, 71, 13, 10, 26, 10}; o.assign(sig, sig + 8); Bytes d; be(d, w); be(d, h); for (u8 x : {8, 2, 0, 0, 0}) d.push_back(x); chunk("IHDR", d);
    Bytes raw; for (int y = 0; y < h; y++) { raw.push_back(0); raw.insert(raw.end(), &rgb[(size_t)y * w * 3], &rgb[(size_t)y * w * 3] + w * 3); }
    d = {0x78, 1}; u32 a = 1, b = 0; for (u8 x : raw) { a = (a + x) % 65521; b = (b + a) % 65521; }      // stored without compression
    for (size_t i = 0; i < raw.size(); i += 65535) { u16 n = (u16)std::min<size_t>(65535, raw.size() - i); d.push_back(i + n >= raw.size()); d.push_back((u8)n); d.push_back(n >> 8); d.push_back((u8)~n); d.push_back((u8)(~n >> 8)); d.insert(d.end(), raw.begin() + i, raw.begin() + i + n); }
    be(d, b << 16 | a); chunk("IDAT", d); chunk("IEND", {});
}
std::vector<Garment> listGarments(const Avatar& A, bool pictures) {
    std::vector<Garment> G; std::map<int, int> byImage; std::vector<int> of(A.mats.size(), -1); std::set<int> used; for (auto& t : A.tris) used.insert(t.mat);
    for (int m : used) { int img = A.mats[m].image, key = img < 0 ? -1 - m : img; auto r = byImage.emplace(key, (int)G.size()); if (r.second) G.push_back({}); of[m] = r.first->second; auto& g = G[r.first->second]; g.mats.push_back(m);
        if (g.name.empty()) { std::string n = A.mats[m].name; size_t p = n.find(" (Instance)"); if (p != std::string::npos) n.erase(p); for (char& c : n) if ((u8)c < 32 || strchr("<>:\"/\\|?*", c)) c = '_'; if (n.size() > 60) { n.resize(60); while (!n.empty() && (n.back() & 0x80)) n.pop_back(); } while (!n.empty() && (n.back() == ' ' || n.back() == '.')) n.pop_back(); g.name = n; } }
    for (size_t i = 0; i < G.size(); i++) { char b[24]; snprintf(b, sizeof b, "%02zu ", i + 1); G[i].name = b + (G[i].name.empty() ? "texture" : G[i].name); }
    if (!pictures) return G;
    const int H = 420, W = 230, X = W * 2 + H; V3 lo{1e9f, 1e9f, 1e9f}, hi = lo * -1; for (auto& v : A.verts) { lo = {std::min(lo.x, v.p.x), std::min(lo.y, v.p.y), std::min(lo.z, v.p.z)}; hi = {std::max(hi.x, v.p.x), std::max(hi.y, v.p.y), std::max(hi.z, v.p.z)}; }
    // Arms may run out of the picture: showing a whole T-pose would make everything tiny.
    float s = (H - 16) / std::max(.01f, hi.y - lo.y), cx = (lo.x + hi.x) / 2; float fwd = 1; if (A.has[B_LToes]) fwd = A.joint[B_LToes].z > A.joint[B_LFoot].z ? 1.f : -1.f; else { float f = 0; for (auto& v : A.verts) if (A.body(v.b[0]) == B_LFoot) f += v.p.z - A.joint[B_LFoot].z; fwd = f < 0 ? -1.f : 1.f; }
    std::vector<int> id[2]; std::vector<float> lit[2];
    for (int e = 0; e < 2; e++) { float f = e ? -fwd : fwd; std::vector<float> z((size_t)W * H, -1e9f); id[e].assign((size_t)W * H, -1); lit[e].assign((size_t)W * H, 0);
        for (auto& t : A.tris) { auto& m = A.mats[t.mat]; float x[3], y[3], d[3]; for (int k = 0; k < 3; k++) { V3 p = A.verts[t.i[k]].p; x[k] = W * .5f + (p.x - cx) * s * f; y[k] = 8 + (hi.y - p.y) * s; d[k] = p.z * f; }
            float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]); if (std::fabs(area) < 1e-6f) continue; int x0 = std::max(0, (int)std::min({x[0], x[1], x[2]})), x1 = std::min(W - 1, (int)std::max({x[0], x[1], x[2]}) + 1), y0 = std::max(0, (int)std::min({y[0], y[1], y[2]})), y1 = std::min(H - 1, (int)std::max({y[0], y[1], y[2]}) + 1);
            for (int Y = y0; Y <= y1; Y++) for (int Q = x0; Q <= x1; Q++) { float a = ((x[1] - Q) * (y[2] - Y) - (x[2] - Q) * (y[1] - Y)) / area, b = ((x[2] - Q) * (y[0] - Y) - (x[0] - Q) * (y[2] - Y)) / area, c = 1 - a - b; if (a < 0 || b < 0 || c < 0) continue; float D = a * d[0] + b * d[1] + c * d[2]; size_t o = (size_t)Y * W + Q; if (D <= z[o]) continue;
                auto &p = A.verts[t.i[0]], &q = A.verts[t.i[1]], &r = A.verts[t.i[2]]; if (m.mode && m.image >= 0) { auto& I = A.images[m.image]; float u = a * p.u + b * q.u + c * r.u, v = a * p.v + b * q.v + c * r.v; if (I.px.empty() || !std::isfinite(u) || !std::isfinite(v)) continue; int iu = std::min(I.w - 1, (int)((u - std::floor(u)) * I.w)), iv = std::min(I.h - 1, (int)((v - std::floor(v)) * I.h)); if (I.px[((size_t)iv * I.w + iu) * 4 + 3] < 100) continue; }
                z[o] = D; id[e][o] = of[t.mat]; V3 n = p.n * a + q.n * b + r.n * c; lit[e][o] = .55f + .45f * std::max(0.f, norm(n).z * f); } } }
    for (size_t i = 0; i < G.size(); i++) { std::vector<u8> px((size_t)X * H * 3, 246); auto put = [&](int x, int y, float r, float g, float b) { u8* q = &px[((size_t)y * X + x) * 3]; q[0] = (u8)std::min(255.f, r); q[1] = (u8)std::min(255.f, g); q[2] = (u8)std::min(255.f, b); };
        for (int e = 0; e < 2; e++) for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { size_t o = (size_t)y * W + x; if (id[e][o] < 0) continue; float l = lit[e][o]; if (id[e][o] == (int)i) put(x + e * W, y, 255 * l, 120 * l, 20 * l); else put(x + e * W, y, 205 * l, 208 * l, 214 * l); }
        auto& m = A.mats[G[i].mats[0]]; const Image* I = m.image >= 0 ? &A.images[m.image] : nullptr; for (int y = 8; y < H - 8; y++) for (int x = 8; x < H - 8; x++) { float bg = ((x / 12 + y / 12) & 1) ? 225.f : 190.f, c[4] = {255, 255, 255, 255};
            if (I && !I->px.empty()) { size_t w = (size_t)((x - 8) * (float)I->w / (H - 16)), h = (size_t)((y - 8) * (float)I->h / (H - 16)); for (int k = 0; k < 4; k++) c[k] = I->px[(h * I->w + w) * 4 + k]; } float a = c[3] / 255 * (m.mode == 2 ? std::min(1.f, m.col[3]) : 1); if (!m.mode) a = 1; float r[3]; for (int k = 0; k < 3; k++) r[k] = std::min(255.f, c[k] * m.col[k]) * a + bg * (1 - a); put(W * 2 + x, y, r[0], r[1], r[2]); }
        png(G[i].png, px, X, H); }
    return G;
}
