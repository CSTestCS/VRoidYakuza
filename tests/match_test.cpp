// Can one part's bone list be taken for another's? match_test physics.bin...
// Every part of every model gets the list the game would write for a random pose. No other part may recognise it, at any offset.
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include "../src/physics.h"
void logf(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); puts(""); }
int main(int c, char** v) try {
    std::vector<Rig> rigs; for (int i = 1; i < c; i++) { std::ifstream f(v[i], std::ios::binary); Bytes b(std::istreambuf_iterator<char>(f), {}); for (size_t at = 0; at < b.size();) rigs.push_back(Rig::load(b, at)); }
    std::mt19937 r(5); std::normal_distribution<float> g; size_t own = 0, lost = 0, mixed = 0, shifted = 0, parts = 0;
    for (int round = 0; round < 3; round++) for (int layout = 0; layout < 3; layout++) { std::vector<std::vector<float>> L; std::vector<std::pair<size_t, size_t>> who; size_t st = matrixStride(layout);
        for (size_t m = 0; m < rigs.size(); m++) { auto& R = rigs[m]; std::vector<Xf> pose(R.bones.size()); for (auto& x : pose) { float q[4], n = 0; for (float& f : q) n += (f = g(r)) * f; n = std::sqrt(n); x.m = quatM(q[0] / n, q[1] / n, q[2] / n, q[3] / n); x.t = {g(r), g(r), g(r)}; }
            for (size_t p = 0; p < R.batches.size(); p++) { auto& b = R.batches[p]; std::vector<float> l(st * b.slot.size()); for (size_t i = 0; i < b.slot.size(); i++) { if (layout) l[st * i + 15] = 1; int s = b.slot[i]; writeMatrix(&l[st * i], layout, pose[s >= JOINT ? R.joints[s - JOINT].bone : s]); } L.push_back(l); who.push_back({m, p}); } }
        parts = L.size(); for (size_t i = 0; i < L.size(); i++) for (size_t j = 0; j < L.size(); j++) { auto& b = rigs[who[j].first].batches[who[j].second];
            for (size_t o = 0; o * st + b.slot.size() * st <= L[i].size(); o++) { bool is = isPalette(L[i].data(), L[i].size(), b, {o * st, layout}); if (i == j && !o) (is ? own : lost)++; else if (is) (o ? shifted : mixed)++; } } }
    printf("%zu models, %zu parts: own list known %zu, not known %zu; taken for another part %zu, for another part at an offset %zu\n", rigs.size(), parts, own, lost, mixed, shifted); puts(lost + mixed + shifted ? "FAIL" : "PASS"); return lost + mixed + shifted != 0;
} catch (std::exception& e) { printf("ERROR %s\n", e.what()); return 1; }
