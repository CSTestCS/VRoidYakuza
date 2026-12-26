// Native harness: convert_test avatar.vrm bone.par outdir character.par...
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include "../src/convert.h"
void logf(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); puts(""); }
static Bytes rd(const std::string& p) { std::ifstream f(p, std::ios::binary); if (!f) fail("open " + p); return Bytes(std::istreambuf_iterator<char>(f), {}); }
static void wr(const std::string& p, const Bytes& b) { std::ofstream(p, std::ios::binary).write((const char*)b.data(), b.size()); }
int main(int c, char** v) try {
    Prepared P = prepareAvatar(rd(v[1]), {}); std::string out = v[3]; if (auto e = getenv("LIST_MAX")) P.listMax = atoi(e); if (auto e = getenv("MODELS")) P.models = atoi(e); std::vector<Par> ps; std::vector<Par*> pp;
    for (int i = 4; i < c; i++) ps.emplace_back(rd(v[i])); for (auto& p : ps) pp.push_back(&p);
    for (auto& p : ps) for (size_t i = 0; i < p.files.size(); i++) if (endsWith(p.files[i].name, ".gmd")) if (float h = gmdHeight(p.read(i))) P.targetHeight = h;
    printf("target %.4f\n", P.targetHeight);
    Par b(rd(v[2])); int i = b.find("c_cm_bone.gmd"); b.add("c_cm_bonv.gmd", convertSkeleton(b.read(i), P, "c_cm_bonv"), i); wr(out + "/bone.par", b.write());
    Bytes ph; for (int k : convertCharacter(pp, P, ph)) wr(out + "/out" + std::to_string(k) + ".par", ps[k].write());
    wr(out + "/physics.bin", ph); for (size_t at = 0; at < ph.size();) { Rig r = Rig::load(ph, at); printf("rig: %zu bones %zu joints %zu colliders %zu parts\n", r.bones.size(), r.joints.size(), r.colliders.size(), r.batches.size()); }
    return 0;
} catch (std::exception& e) { printf("ERROR %s\n", e.what()); return 1; }
