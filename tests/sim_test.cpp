// Native checks of the simulation and the matrix search: sim_test physics.bin
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <iterator>
#include "../src/physics.h"
void logf(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); puts(""); }
static int bad = 0; static void check(bool ok, const char* what, float v = 0) { printf("%s %s (%.5f)\n", ok ? "ok  " : "FAIL", what, v); bad += !ok; }
static Xf turnY(float a, V3 t) { return {quatM(0, std::sin(a / 2), 0, std::cos(a / 2)), t}; }
static float strain(const Sim& s) { float w = 0; for (size_t i = 0; i < s.rig.joints.size(); i++) { auto& j = s.rig.joints[i]; w = std::max(w, std::fabs(len(s.local[i] * j.tail - s.local[i] * j.head) - len(j.tail - j.head))); if (j.parent >= 0) w = std::max(w, len(s.local[i] * j.head - s.local[j.parent] * j.head)); } return w; }
static float bend(const Sim& s) { float w = 0; for (size_t i = 0; i < s.local.size(); i++) w = std::max(w, len(s.local[i] * s.rig.joints[i].tail - s.rig.joints[i].tail)); return w; }
template <class F> static float play(Sim& s, float secs, int fps, F pose) { float w = 0; for (int i = 0; i < secs * fps; i++) { Xf m = pose(i / (float)fps); for (u32 b = 0; b < s.rig.bones.size(); b++) s.capture(b, m); s.advance(1.f / fps); s.begin(); w = std::max(w, strain(s)); } return w; }
int main(int, char** v) {
    std::ifstream f(v[1], std::ios::binary); Bytes d(std::istreambuf_iterator<char>(f), {}); size_t at = 0; Rig R = Rig::load(d, at);
    auto still = [](float) { return turnY(.4f, {5, 0, -3}); };
    { Sim s(R); play(s, 3, 60, still); float a = bend(s); play(s, 1, 60, still); check(std::fabs(bend(s) - a) < 5e-4f, "settles when standing still", bend(s) - a);
      float in = 0; for (size_t i = 0; i < R.joints.size(); i++) { auto& j = R.joints[i]; V3 t = s.local[i] * j.tail; for (int c : j.colliders) { auto& k = R.colliders[c]; if (len(k.a - k.b) < 1e-6f && !k.inside) in = std::max(in, k.radius + j.radius - len(t - k.a)); } } check(in < .02f, "stays outside the body", in); }
    float sway[3]; int n = 0; for (int fps : {30, 60, 144}) { Sim s(R); play(s, 2, fps, still); float base = bend(s), w = play(s, 1.5f, fps, [](float t) { return turnY(.4f + .8f * std::sin(t * 6), {5 + .1f * std::sin(t * 9), 0, -3}); }); sway[n++] = bend(s); printf("fps %d rest %.4f moving %.4f\n", fps, base, bend(s)); check(w < 1e-3f, "bones keep their length and stay attached", w); }
    check(std::max({sway[0], sway[1], sway[2]}) < 1.8f * std::min({sway[0], sway[1], sway[2]}), "similar at 30, 60 and 144 fps", sway[0] / sway[2]); check(sway[1] > .01f, "swings when moving", sway[1]);
    float run[2]; for (int k = 0; k < 2; k++) { Sim s(R); s.opt.movement = k ? 1.f : .3f; play(s, 3, 60, [](float t) { return turnY(0, {0, 0, 6 * t}); }); run[k] = bend(s); } check(run[0] < run[1], "running streams less with the default setting", run[0] / run[1]);
    { Sim s(R), t(R); s.opt.movement = t.opt.movement = 0; play(s, 2, 60, still); play(t, 2, 60, [](float x) { return turnY(3 * x, {6 * x, 0, 0}); }); check(std::fabs(bend(s) - bend(t)) < 2e-3f, "movement 0 ignores where the body goes", bend(s) - bend(t)); }
    { Sim s(R); play(s, 1, 60, still); float a = bend(s); play(s, 1 / 30.f, 60, [](float) { return turnY(2, {500, 30, 2}); }); check(bend(s) < a + .05f, "no whip after teleporting", bend(s) - a); }
    // Frame times waver; hair and cloth must not tremble because of it: no joint may go forth and back from one frame to the next.
    for (int fps : {40, 60, 120}) { Sim s(R); unsigned g = 7; std::vector<std::vector<V3>> h; int shakes = 0, all = 0; for (int f = 0; f < fps * 8; f++) { g = g * 1103515245 + 12345; float t = f / (float)fps, dt = (1 + .4f * ((g >> 16 & 1023) / 511.5f - 1)) / fps; Xf m = turnY(.3f * std::sin(t * 3), {0, .01f * std::sin(t * 12), 1.6f * t}); for (u32 b = 0; b < R.bones.size(); b++) s.capture(b, m); s.advance(dt); s.begin();
            std::vector<V3> p; for (size_t i = 0; i < R.joints.size(); i++) p.push_back(s.local[i] * R.joints[i].tail); h.push_back(p); if (h.size() > 4) h.erase(h.begin()); if (f > fps * 2) for (size_t i = 0; i < p.size(); i++) { V3 a = h[1][i] - h[0][i], b = h[2][i] - h[1][i], c = h[3][i] - h[2][i]; all++; shakes += dot(a, b) < 0 && dot(b, c) < 0 && std::min(len(a), std::min(len(b), len(c))) > .0005f; } }
        check(shakes * 200 < all, "does not tremble when frame times waver", 100.f * shakes / all); }
    { Sim s(R); float w = play(s, 2, 20, [](float t) { return turnY(std::sin(t * 40) * 3, {std::sin(t * 77) * .9f, std::cos(t * 50), 0}); }); check(w < 2e-3f, "survives violent motion at 20 fps", w); }
    { Sim s(R); Xf big = still(0); for (auto& c : big.m.c) c = c * 1.5f; float w = play(s, 1, 60, [&](float) { return big; }); check(w < 2e-3f, "scaled models", w); }
    // The game animates with either skeleton; the avatar must keep its own bone lengths, connected joints and foot height.
    for (int which = 0; which < 2; which++) { Sim s(R); size_t n = R.bones.size(); float gap = 0, foot = 0, link = 0; for (int f = 0; f < 90; f++) { std::vector<Xf> W(n); Xf world = turnY(f * .05f, {f * .02f, 0, 3}); float yo = 1e9f, ya = 1e9f;
            for (size_t i = 0; i < n; i++) { auto& b = R.bones[i]; auto at = [&](int q) { return which ? R.bones[q].original : R.bones[q].avatar; }; float a = .35f * std::sin(f * .2f + i); Xf r; r.m = quatM(std::sin(a / 2), 0, 0, std::cos(a / 2)); int p = b.parent; if (p >= 0) { r.t = W[p] * at(i) - W[p].m * (r.m * V3{}); r.m = W[p].m * r.m; if (b.loose) { r.t = world * (at(i)); } r.t = r.t - r.m * at(i); } else { r.m = world.m * r.m; r.t = world * at(i) - r.m * at(i); } W[i] = r; }
            std::vector<Xf> S(n); for (size_t i = 0; i < n; i++) { S[i].m = W[i].m; S[i].t = W[i] * (which ? R.bones[i].original : R.bones[i].avatar) - W[i].m * R.bones[i].avatar; s.capture((int)i, S[i]); } s.advance(1 / 60.f);
            for (size_t i = 0; i < n; i++) { auto& b = R.bones[i]; Xf q = s.apply((int)i, S[i]); if (b.parent >= 0) gap = std::max(gap, len(q * b.avatar - s.apply(b.parent, S[b.parent]) * b.avatar)); if (b.kind == 2) { ya = std::min(ya, (q * b.avatar).y - b.avatar.y); yo = std::min(yo, (S[i] * b.avatar).y - (which ? b.original : b.avatar).y); } } foot = std::max(foot, std::fabs(ya - yo));
            for (size_t i = 0; i < R.joints.size(); i++) if (R.joints[i].parent < 0) link = std::max(link, len(s.apply(JOINT + (int)i, S[R.joints[i].bone]) * R.joints[i].head - s.apply(R.joints[i].bone, S[R.joints[i].bone]) * R.joints[i].head)); s.begin(); }
        check(s.skeleton == which, which ? "recognises the original skeleton" : "recognises the avatar's skeleton", (float)s.skeleton); check(gap < 1e-3f, "bones keep the avatar's lengths", gap); check(foot < 1e-3f, "feet keep their height", foot); check(link < 1e-3f, "hair stays attached to the body", link); }
    for (int l = 0; l < 3; l++) for (auto& b : R.batches) { size_t st = matrixStride(l), k = b.slot.size(); std::vector<float> buf(400 + st * k + 32, .37f); for (int i = 0; i < 160; i += 16) for (int q = 0; q < 16; q++) buf[i + q] = q % 5 == 0; size_t at2 = 236;
        for (size_t i = 0; i < k; i++) { float* o = &buf[at2 + st * i]; if (st == 16) for (int q = 0; q < 16; q++) o[q] = q == 15; int s = b.slot[i], bone = s >= JOINT ? R.joints[s - JOINT].bone : s; writeMatrix(o, l, turnY(.1f * bone + .3f, {1.f * bone, 2, 3})); }
        Palette p; bool ok = findPalette(buf.data(), buf.size(), b, 0, p); if (!ok || p.at != at2 || p.layout != l) check(false, "finds the bone matrices", (float)l); buf[at2 + st + 1] += .3f; if (findPalette(buf.data(), buf.size(), b, at2, p) && p.at == at2) check(false, "rejects other data"); }
    puts(bad ? "FAILED" : "PASS"); return bad != 0;
}
