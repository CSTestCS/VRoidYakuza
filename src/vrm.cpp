#include "vrm.h"
#include "json.h"
#include <algorithm>
#include <functional>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "../third_party/stb/stb_image.h"

int boneParent(int b) {
    static const int p[] = {-1, B_Hips, B_Spine, B_Chest, B_Neck, B_Chest, B_LShoulder, B_LUpArm, B_LLoArm, B_Hips, B_LThigh, B_LShin, B_LFoot,
        B_LHand, B_LThumb1, B_LThumb2, B_LHand, B_LIndex1, B_LIndex2, B_LHand, B_LMiddle1, B_LMiddle2, B_LHand, B_LRing1, B_LRing2, B_LHand, B_LLittle1, B_LLittle2};
    if (b < B_RShoulder) return p[b];
    int q = p[b - SIDE]; return q >= B_LShoulder ? q + SIDE : q;
}
static int boneByName(const std::string& n, bool v1) {
    static const char* c[] = {"hips", "spine", "chest", "neck", "head"};
    for (int i = 0; i < 5; i++) if (n == c[i]) return i;
    static const char* l[] = {"Shoulder", "UpperArm", "LowerArm", "Hand", "UpperLeg", "LowerLeg", "Foot", "Toes"};
    static const char* f[] = {"Thumb", "Index", "Middle", "Ring", "Little"};
    bool left = !n.compare(0, 4, "left"), right = !n.compare(0, 5, "right");
    if (!left && !right) return -1;
    std::string r = n.substr(left ? 4 : 5); int off = left ? 0 : SIDE;
    for (int i = 0; i < 8; i++) if (r == l[i]) return B_LShoulder + i + off;
    for (int i = 0; i < 5; i++) if (!r.compare(0, strlen(f[i]), f[i])) {
        auto seg = r.substr(strlen(f[i])); int k = -1;
        if (i == 0 && v1) k = seg == "Metacarpal" ? 0 : seg == "Proximal" ? 1 : seg == "Distal" ? 2 : -1;
        else k = seg == "Proximal" ? 0 : seg == "Intermediate" ? 1 : seg == "Distal" ? 2 : -1;
        return k < 0 ? -1 : B_LThumb1 + 3 * i + k + off;
    }
    return -1;
}

Avatar loadVrm(const Bytes& file) {
    Bytes& fb = const_cast<Bytes&>(file); View v{fb, false};
    if (file.size() < 20 || memcmp(file.data(), "glTF", 4)) fail("This is not a VRM file (expected binary glTF).");
    size_t o = 12; const u8* bin = nullptr; size_t binN = 0; Json g;
    while (o + 8 <= file.size()) {
        u32 n = v.r32(o), t = v.r32(o + 4); o += 8; v.chk(o, n);
        if (t == 0x4E4F534A) g = JsonParser{(const char*)&file[o], (const char*)&file[o] + n}.val();
        else if (t == 0x004E4942 && !bin) { bin = &file[o]; binN = n; }
        o += n; o = (o + 3) & ~3ull;
    }
    if (!g || !bin) fail("The VRM file is damaged.");
    auto &x0 = g["extensions"]["VRM"], &x1 = g["extensions"]["VRMC_vrm"];
    if (!x0 && !x1) fail("The file is a 3D model but not a VRM avatar. Export it from VRoid Studio as VRM.");
    Avatar A;

    // Node transforms.
    auto& nodes = g["nodes"]; size_t N = nodes.size();
    std::vector<int> parent(N, -1); std::vector<Xf> local(N), world(N); std::vector<char> done(N);
    for (size_t i = 0; i < N; i++) {
        auto& nd = nodes[i];
        for (auto& c : nd["children"].a) if ((size_t)c.i() < N) parent[c.i()] = (int)i;
        if (auto& m = nd["matrix"]) { for (int k = 0; k < 3; k++) local[i].m.c[k] = {m[k * 4].f(), m[k * 4 + 1].f(), m[k * 4 + 2].f()}; local[i].t = {m[12].f(), m[13].f(), m[14].f()}; }
        else {
            auto &r = nd["rotation"], &s = nd["scale"], &t = nd["translation"];
            local[i].m = quatM(r[0].f(), r[1].f(), r[2].f(), r[3].f(1));
            local[i].m.c[0] = local[i].m.c[0] * s[0].f(1); local[i].m.c[1] = local[i].m.c[1] * s[1].f(1); local[i].m.c[2] = local[i].m.c[2] * s[2].f(1);
            local[i].t = {t[0].f(), t[1].f(), t[2].f()};
        }
    }
    std::function<void(size_t, int)> solve = [&](size_t i, int d) { if (done[i]) return; if (d > 500) fail("VRM: cyclic nodes"); if (parent[i] >= 0) { solve(parent[i], d + 1); world[i] = world[parent[i]] * local[i]; } else world[i] = local[i]; done[i] = 1; };
    for (size_t i = 0; i < N; i++) solve(i, 0);

    // Humanoid bones.
    std::vector<int> nodeBone(N, -1);
    auto setBone = [&](const std::string& name, int node, bool v1) {
        if ((size_t)node >= N) return;
        int b = boneByName(name, v1);
        if (b < 0) return;
        nodeBone[node] = b; A.has[b] = true; A.joint[b] = world[node].t;
    };
    int upperChest = -1;
    if (x1) for (auto& kv : x1["humanoid"]["humanBones"].o) { if (kv.first == "upperChest") upperChest = kv.second["node"].i(); setBone(kv.first, kv.second["node"].i(), true); }
    else for (auto& hb : x0["humanoid"]["humanBones"].a) { if (hb["bone"].s == "upperChest") upperChest = hb["node"].i(); setBone(hb["bone"].s, hb["node"].i(), false); }
    if (!A.has[B_Chest] && (size_t)upperChest < N) { nodeBone[upperChest] = B_Chest; A.has[B_Chest] = true; A.joint[B_Chest] = world[upperChest].t; }
    for (int b : std::initializer_list<int>{B_Hips, B_Spine, B_Head, B_LUpArm, B_LLoArm, B_LHand, B_LThigh, B_LShin, B_LFoot, B_LUpArm + SIDE, B_LLoArm + SIDE, B_LHand + SIDE, B_LThigh + SIDE, B_LShin + SIDE, B_LFoot + SIDE})
        if (!A.has[b]) fail("The VRM avatar is missing a required humanoid bone.");
    // Every other node (hair, skirt, accessories...) follows its closest humanoid ancestor.
    // Hair and cloth joints (spring bones) are kept as joints of their own.
    std::vector<int> nodeSwing(N, -1);
    // VRM 1.0 helper nodes that aim at a joint (sleeves, thighs) move with the limb leading to that joint.
    auto boneOf = [&](int n) { for (; n >= 0; n = parent[n]) { if (nodeBone[n] >= 0) return nodeBone[n]; if (nodeSwing[n] >= 0) return B_Count + nodeSwing[n];
        int src = nodes[n]["extensions"]["VRMC_node_constraint"]["constraint"]["aim"]["source"].i(); if ((size_t)src < N && nodeBone[src] >= 0 && boneParent(nodeBone[src]) >= 0) return boneParent(nodeBone[src]); } return (int)B_Hips; };
    {
        struct Src { int node, next; V3 tail; float stiffness, drag, gravity, radius; V3 down; std::vector<int> groups; }; std::vector<Src> src; std::vector<char> taken(N); std::vector<std::vector<int>> groups;
        auto vec = [](const Json& j, V3 d) { return j.size() == 3 ? V3{j[0].f(), j[1].f(), j[2].f()} : j.t == Json::Obj ? V3{j["x"].f(), j["y"].f(), j["z"].f()} : d; };
        auto usable = [&](int n) { return (size_t)n < N && nodeBone[n] < 0 && !taken[n]; };
        auto collider = [&](int n, V3 a, V3 b, float r, bool inside) { if ((size_t)n >= N || !(r >= 0)) return -1; A.colliders.push_back({n, world[n] * a, world[n] * b, r * len(world[n].m.c[1]), inside}); return (int)A.colliders.size() - 1; };
        auto add = [&](int n, V3 tail, const Json& p, const char* stiff, std::vector<int> gr) { if (!usable(n) || !(len(tail - world[n].t) > 1e-4f) || src.size() >= 4000) return; taken[n] = 1; auto lim = [](float v, float hi) { return v >= 0 ? std::min(v, hi) : 0; };
            V3 down = norm(vec(p["gravityDir"], {0, -1, 0})); src.push_back({n, -1, tail, lim(p[stiff].f(1), 100), lim(p["dragForce"].f(.4f), 1), lim(p["gravityPower"].f(0), 100), lim(p["hitRadius"].f(0), 1) * len(world[n].m.c[1]), down, std::move(gr)}); };
        if (auto& sb = g["extensions"]["VRMC_springBone"]) {
            std::vector<int> ids; for (auto& c : sb["colliders"].a) { auto &s = c["shape"]["sphere"], &k = c["shape"]["capsule"]; V3 o; if (s) { o = vec(s["offset"], {}); ids.push_back(collider(c["node"].i(), o, o, s["radius"].f(), s["inside"].b())); } else if (k) ids.push_back(collider(c["node"].i(), vec(k["offset"], {}), vec(k["tail"], {}), k["radius"].f(), k["inside"].b())); else ids.push_back(-1); }
            for (auto& q : sb["colliderGroups"].a) { groups.emplace_back(); for (auto& c : q["colliders"].a) if ((size_t)c.i() < ids.size() && ids[c.i()] >= 0) groups.back().push_back(ids[c.i()]); }
            for (auto& s : sb["springs"].a) { std::vector<int> gr; for (auto& q : s["colliderGroups"].a) gr.push_back(q.i()); auto& js = s["joints"].a; for (size_t i = 0; i + 1 < js.size(); i++) { int t = js[i + 1]["node"].i(); if ((size_t)t < N) add(js[i]["node"].i(), world[t].t, js[i], "stiffness", gr); } }
        } else if (auto& sa = x0["secondaryAnimation"]) {
            // VRM 0.x: every descendant of the listed bones swings; the last one gets a 7 cm virtual tail. Collider offsets have z reversed.
            for (auto& q : sa["colliderGroups"].a) { groups.emplace_back(); for (auto& c : q["colliders"].a) { V3 o = vec(c["offset"], {}); o.z = -o.z; int id = collider(q["node"].i(), o, o, c["radius"].f(), false); if (id >= 0) groups.back().push_back(id); } }
            for (auto& s : sa["boneGroups"].a) { std::vector<int> gr, todo; for (auto& q : s["colliderGroups"].a) gr.push_back(q.i()); for (auto& b : s["bones"].a) todo.push_back(b.i());
                while (!todo.empty()) { int n = todo.back(); todo.pop_back(); if (!usable(n)) continue; auto& ch = nodes[n]["children"].a; V3 up = parent[n] >= 0 ? world[n].t - world[parent[n]].t : V3{0, -1, 0}, tail = world[n].t + norm(up) * .07f; for (auto& c : ch) if ((size_t)c.i() < N) { tail = world[c.i()].t; break; }
                    add(n, tail, s, "stiffiness", gr); for (auto& c : ch) if (taken[n]) todo.push_back(c.i()); } }
        }
        auto depth = [&](int n) { int d = 0; while ((n = parent[n]) >= 0) d++; return d; }; std::stable_sort(src.begin(), src.end(), [&](auto& a, auto& b) { return depth(a.node) < depth(b.node); });
        for (size_t i = 0; i < src.size(); i++) nodeSwing[src[i].node] = (int)i;
        for (auto& s : src) { AJoint j{world[s.node].t, s.tail, parent[s.node] >= 0 ? boneOf(parent[s.node]) : (int)B_Hips, 0, s.stiffness, s.drag, s.gravity, s.radius, s.down, {}}; if (nodeSwing[s.node] <= j.parent - B_Count) j.parent = B_Hips;
            j.bone = A.body(j.parent); for (int q : s.groups) if ((size_t)q < groups.size()) j.colliders.insert(j.colliders.end(), groups[q].begin(), groups[q].end()); A.swing.push_back(std::move(j)); }
        for (auto& c : A.colliders) c.bone = A.body(boneOf(c.bone));
    }

    // Buffers.
    auto acc = [&](int ai, int comps, auto&& put) {
        auto& a = g["accessors"][(size_t)ai]; if (!a || !a["bufferView"]) fail("VRM: unsupported mesh data (compressed?)");
        auto& bv = g["bufferViews"][(size_t)a["bufferView"].i()];
        int ct = a["componentType"].i(); size_t cs = ct == 5120 || ct == 5121 ? 1 : ct == 5122 || ct == 5123 ? 2 : 4;
        size_t n = a["count"].i(0), st = bv["byteStride"].i(0), off = (size_t)bv["byteOffset"].i(0) + a["byteOffset"].i(0);
        if (!st) st = cs * comps;
        if (n && (off > binN || off + st * (n - 1) + cs * comps > binN)) fail("VRM: mesh data outside file");
        bool nz = a["normalized"].b();
        for (size_t i = 0; i < n; i++) for (int k = 0; k < comps; k++) {
            const u8* p = bin + off + st * i + cs * k; double x = 0;
            switch (ct) { case 5120: x = nz ? std::max((int8_t)*p / 127., -1.) : (int8_t)*p; break; case 5121: x = nz ? *p / 255. : *p; break;
                case 5122: { int16_t s; memcpy(&s, p, 2); x = nz ? std::max(s / 32767., -1.) : s; break; } case 5123: { u16 s; memcpy(&s, p, 2); x = nz ? s / 65535. : s; break; }
                case 5125: { u32 s; memcpy(&s, p, 4); x = s; break; } default: { float f; memcpy(&f, p, 4); x = f; } }
            put(i, k, x);
        }
        return n;
    };

    // Images and materials.
    for (auto& im : g["images"].a) {
        Image I; auto& bv = g["bufferViews"][(size_t)im["bufferView"].i()];
        size_t off = bv["byteOffset"].i(0), n = bv["byteLength"].i(0);
        int c; if (bv && off <= binN && n <= binN - off) if (u8* p = stbi_load_from_memory(bin + off, (int)n, &I.w, &I.h, &c, 4)) { I.px.assign(p, p + (size_t)I.w * I.h * 4); stbi_image_free(p); }
        A.images.push_back(std::move(I));
    }
    auto lin2srgb = [](float c) { c = std::min(1.f, std::max(0.f, c)); return c <= .0031308f ? c * 12.92f : 1.055f * std::pow(c, 1 / 2.4f) - .055f; };
    for (size_t i = 0; i < g["materials"].size(); i++) {
        auto& m = g["materials"][i]; AMat M; M.name = m["name"].s;
        auto& pb = m["pbrMetallicRoughness"];
        if (auto& t = pb["baseColorTexture"]) M.image = g["textures"][(size_t)t["index"].i()]["source"].i();
        for (int k = 0; k < 4; k++) M.col[k] = pb["baseColorFactor"][k].f(1);
        M.mode = m["alphaMode"].s == "MASK" ? 1 : m["alphaMode"].s == "BLEND" ? 2 : 0;
        M.cutoff = m["alphaCutoff"].f(.5f); M.twoSided = m["doubleSided"].b(); M.queue = M.mode == 2 ? 3000 : 2000;
        auto& mp = x0["materialProperties"][i];
        if (mp && mp["shader"].s != "VRM_USE_GLTFSHADER") {
            if (auto& t = mp["textureProperties"]["_MainTex"]) M.image = g["textures"][(size_t)t.i()]["source"].i();
            if (auto& c = mp["vectorProperties"]["_Color"]) for (int k = 0; k < 4; k++) M.col[k] = c[k].f(1);   // stored in sRGB already
            if (auto& c = mp["floatProperties"]["_Cutoff"]) M.cutoff = c.f(.5f);
            if (auto& c = mp["floatProperties"]["_CullMode"]) M.twoSided = c.i() == 0;
            if (auto& c = mp["floatProperties"]["_BlendMode"]) M.mode = std::min(2, std::max(0, c.i()));
            if (mp["renderQueue"].i() > 0) M.queue = mp["renderQueue"].i();
        } else {
            for (int k = 0; k < 3; k++) M.col[k] = lin2srgb(M.col[k]);
            M.queue += m["extensions"]["VRMC_materials_mtoon"]["renderQueueOffsetNumber"].i(0);
        }
        if (M.image >= (int)A.images.size() || (M.image >= 0 && A.images[M.image].px.empty())) M.image = -1;
        A.mats.push_back(M);
    }
    if (A.mats.empty()) A.mats.push_back({});

    // Meshes. Everything is brought into bind-pose world space.
    float topAll = -1e9f, topSkin = -1e9f, sole = 1e9f, low = 1e9f;
    for (size_t ni = 0; ni < N; ni++) {
        int mi = nodes[ni]["mesh"].i(); if (mi < 0) continue;
        auto& skin = g["skins"][(size_t)nodes[ni]["skin"].i()];
        std::vector<Xf> jx; std::vector<u16> jb;
        if (skin) {
            size_t J = skin["joints"].size(); std::vector<float> ib(J * 16); for (size_t j = 0; j < J; j++) for (int k = 0; k < 4; k++) ib[j * 16 + k * 5] = 1;
            if (skin["inverseBindMatrices"]) acc(skin["inverseBindMatrices"].i(), 16, [&](size_t i, int k, double x) { if (i < J) ib[i * 16 + k] = (float)x; });
            for (size_t j = 0; j < J; j++) {
                int nd = skin["joints"][j].i(); if ((size_t)nd >= N) fail("VRM: bad skin");
                Xf b; for (int k = 0; k < 3; k++) b.m.c[k] = {ib[j * 16 + k * 4], ib[j * 16 + k * 4 + 1], ib[j * 16 + k * 4 + 2]}; b.t = {ib[j * 16 + 12], ib[j * 16 + 13], ib[j * 16 + 14]};
                jx.push_back(world[nd] * b); jb.push_back((u16)boneOf(nd));
            }
        }
        auto& mesh = g["meshes"][(size_t)mi]; bool hairMesh = lower(mesh["name"].s + nodes[ni]["name"].s).find("hair") != std::string::npos;
        std::map<int, u32> shared;    // VRoid primitives often share one vertex pool
        for (auto& pr : mesh["primitives"].a) {
            if (pr["mode"].i(4) != 4) continue;
            auto& at = pr["attributes"]; int pa = at["POSITION"].i(); if (pa < 0) continue;
            int mat = std::min((int)A.mats.size() - 1, std::max(0, pr["material"].i(0)));
            bool hair = hairMesh || lower(A.mats[mat].name).find("hair") != std::string::npos;
            u32 base; auto it = shared.find(pa);
            if (it != shared.end()) base = it->second;
            else {
                shared[pa] = base = (u32)A.verts.size();
                size_t n = g["accessors"][(size_t)pa]["count"].i(0); A.verts.resize(base + n);
                std::vector<float> P(n * 3), Nn(n * 3), T(n * 2), W(n * 4); std::vector<u32> J(n * 4);
                auto rd = [&](const char* nm, int c, auto& dst) { if (at[nm]) acc(at[nm].i(), c, [&](size_t i, int k, double x) { if (i < n) dst[i * c + k] = x; }); };
                rd("POSITION", 3, P); rd("NORMAL", 3, Nn); rd("TEXCOORD_0", 2, T); rd("WEIGHTS_0", 4, W); rd("JOINTS_0", 4, J);
                for (size_t i = 0; i < n; i++) {
                    AVert& q = A.verts[base + i]; q = {}; V3 p{P[i * 3], P[i * 3 + 1], P[i * 3 + 2]}, nn{Nn[i * 3], Nn[i * 3 + 1], Nn[i * 3 + 2]};
                    q.u = T[i * 2]; q.v = T[i * 2 + 1]; float sum = 0;
                    if (!jx.empty()) for (int k = 0; k < 4; k++) if (J[i * 4 + k] < jx.size() && W[i * 4 + k] > 0) sum += W[i * 4 + k];
                    if (sum <= 0) { q.p = world[ni] * p; q.n = norm(world[ni].m.inverse().transposed() * nn); q.b[0] = (u16)boneOf((int)ni); q.w[0] = 1; continue; }
                    std::map<u16, float> bw; V3 pp, pn;
                    for (int k = 0; k < 4; k++) { u32 j = J[i * 4 + k]; float w = W[i * 4 + k] / sum; if (j >= jx.size() || w <= 0) continue; pp = pp + (jx[j] * p) * w; pn = pn + (jx[j].m * nn) * w; bw[jb[j]] += w; }
                    q.p = pp; q.n = norm(pn);
                    int c = 0; for (auto& x : bw) if (c < 4) { q.b[c] = x.first; q.w[c++] = x.second; }
                }
            }
            size_t cnt = A.verts.size() - base; std::vector<u32> ix;
            if (pr["indices"]) acc(pr["indices"].i(), 1, [&](size_t, int, double x) { ix.push_back((u32)x); }); else for (u32 i = 0; i < cnt; i++) ix.push_back(i);
            for (size_t i = 0; i + 2 < ix.size(); i += 3) {
                if (ix[i] >= cnt || ix[i + 1] >= cnt || ix[i + 2] >= cnt) fail("VRM: bad index");
                if (ix[i] == ix[i + 1] || ix[i + 1] == ix[i + 2] || ix[i] == ix[i + 2]) continue;
                ATri t{{base + ix[i], base + ix[i + 1], base + ix[i + 2]}, mat}; A.tris.push_back(t);
                for (u32 k : t.i) { auto& q = A.verts[k]; topAll = std::max(topAll, q.p.y); low = std::min(low, q.p.y); int b = A.body(q.b[0]);
                    if (b == B_Head && !hair) topSkin = std::max(topSkin, q.p.y);
                    if (b == B_LFoot || b == B_LToes || b == B_LFoot + SIDE || b == B_LToes + SIDE) sole = std::min(sole, q.p.y); }
            }
        }
    }
    if (A.tris.empty()) fail("The VRM avatar contains no visible mesh.");
    A.sole = sole < 1e8f ? sole : low; A.headTop = topSkin > A.joint[B_Head].y ? topSkin : topAll;
    if (!(A.headTop - A.sole > 0.05f)) fail("The VRM avatar has no measurable height.");
    logf("avatar: %zu vertices, %zu triangles, %zu materials, height %.3f m (without hair), %zu swinging joints, %zu colliders", A.verts.size(), A.tris.size(), A.mats.size(), A.headTop - A.sole, A.swing.size(), A.colliders.size());
    return A;
}
