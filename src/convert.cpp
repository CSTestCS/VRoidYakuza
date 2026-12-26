#include "convert.h"
#include <algorithm>
#include <functional>
#include <set>

// ---- GMD container (Old Engine, version 2.x / 3.x) ---------------------------------------------------------
enum Sec { NODE, OBJ, MESH, ATTR, MATL, MATRIX, VBUF, VDATA, TEX, SHADER, NAME, INDEX, DRAW, MLIST, U12, U13, U14, SEC_COUNT };
static const u32 SEC_SIZE[SEC_COUNT] = {128, 64, 64, 128, 16, 64, 32, 1, 32, 32, 32, 2, 1, 1, 128, 2, 128};
static size_t secHeader(int s) { return s < U12 ? 48 + 8 * s : 48 + 8 * 14 + 48 + 8 * (s - U12); }
constexpr size_t OVERALL = 48 + 8 * 14, FLAGS = OVERALL + 48 + 24, HEADER = FLAGS + 24;

struct Comp { size_t off = 0; int n = 0, fmt = -1; };      // fmt: 0 float, 1 half, 2/3 byte
struct Layout { Comp pos, weight, bone, normal, tangent, unk, c0, c1, uv[8]; int uvs = 0; size_t size = 0; };
static Layout parseLayout(u64 f) {
    Layout L; auto add = [&](Comp& c, int n, int fmt) { c = {L.size, n, fmt}; L.size += n * (fmt == 0 ? 4 : fmt == 1 ? 2 : 1); };
    auto vec = [&](Comp& c, bool on, int bit, int full) { int k = f >> bit & 3; if (on) add(c, k == 0 ? full : 4, k); };
    add(L.pos, (f & 7) == 3 ? 3 : 4, f >> 3 & 1);
    vec(L.weight, f & 0x70, 7, 4); if (f & 0x200) add(L.bone, 4, 2);
    vec(L.normal, f & 0x400, 11, 3); vec(L.tangent, f & 0x2000, 14, 3); vec(L.unk, f & 0x10000, 17, 3); vec(L.c0, f & 0x200000, 22, 4); vec(L.c1, f & 0x1000000, 25, 4);
    int cnt = f >> 28 & 15;
    if (f >> 27 & 1) for (int i = 0; i < 8 && L.uvs < cnt; i++) { int s = f >> (32 + 4 * i) & 15; if (s == 15) continue; int k = s >> 2; static const int n[] = {2, 3, 4, 1}; if (k >= 2) add(L.uv[L.uvs++], 4, 2); else add(L.uv[L.uvs++], n[s & 3], k); }
    return L;
}

struct Gmd {
    Bytes head; bool be, vbe; Bytes s[SEC_COUNT];
    struct Node { std::string name; int parent = -1, matrix; Xf old, now; V3 delta; };
    std::vector<Node> nodes; std::vector<int> order;
    View h() { return {head, be}; } View v(int i) { return {s[i], be}; }
    size_t count(int i) const { return s[i].size() / SEC_SIZE[i]; }
    std::string str(int sec, int i) { auto& b = s[sec]; if (i < 0 || (size_t)i * 32 + 32 > b.size()) return ""; auto p = (const char*)&b[i * 32 + 2]; return std::string(p, strnlen(p, 30)); }
    static void putStr(View v, size_t o, const std::string& t) { u32 c = 0; for (u8 ch : t) c += ch; memset(&v.d[o], 0, 32); memcpy(&v.d[o + 2], t.data(), std::min<size_t>(30, t.size())); v.w16(o, (u16)c); }

    explicit Gmd(const Bytes& f) {
        if (!isGmd(f)) fail("not a GMD model");
        head.assign(f.begin(), f.begin() + HEADER); be = f[5] == 1; u8 ve = f[4]; vbe = (ve >= 1 && ve <= 3) || ve == 6;
        u32 major = h().r32(8) >> 16; if (major != 2 && major != 3) fail("unsupported GMD version " + std::to_string(major));
        for (int i = 0; i < SEC_COUNT; i++) { u64 p = h().r32(secHeader(i)), n = (u64)h().r32(secHeader(i) + 4) * SEC_SIZE[i]; if (p > f.size() || n > f.size() - p) fail("GMD: section outside file"); s[i].assign(f.begin() + p, f.begin() + p + n); }
        size_t N = count(NODE); nodes.resize(N); View nv = v(NODE); std::vector<char> child(N);
        for (size_t i = 0; i < N; i++) { nodes[i].name = str(NAME, (int)nv.r32(i * 128 + 24)); nodes[i].matrix = (int)nv.r32(i * 128 + 16);
            int c = (int)nv.r32(i * 128 + 4); size_t guard = 0; while (c >= 0) { if ((size_t)c >= N || c == (int)i || ++guard > N) fail("GMD: bad hierarchy"); nodes[c].parent = (int)i; child[c] = 1; c = (int)nv.r32(c * 128 + 8); } }
        std::vector<char> seen(N); std::function<void(int, size_t)> visit = [&](int i, size_t d) { if (seen[i]) return; if (d > N) fail("GMD: cyclic hierarchy"); if (nodes[i].parent >= 0) visit(nodes[i].parent, d + 1); seen[i] = 1; order.push_back(i); };
        for (size_t i = 0; i < N; i++) visit((int)i, 0);
        for (int i : order) { size_t o = i * 128 + 32; Xf l; l.t = {nv.rf(o), nv.rf(o + 4), nv.rf(o + 8)}; l.m = quatM(nv.rf(o + 16), nv.rf(o + 20), nv.rf(o + 24), nv.rf(o + 28));
            for (int k = 0; k < 3; k++) { float q = nv.rf(o + 32 + 4 * k); l.m.c[k] = l.m.c[k] * (q == 0 ? 1 : q); }
            nodes[i].old = nodes[i].parent >= 0 ? nodes[nodes[i].parent].old * l : l; nodes[i].now = nodes[i].old; }
    }
    int node(const std::string& n) const { for (size_t i = 0; i < nodes.size(); i++) if (nodes[i].name == n) return (int)i; return -1; }

    // Moves joints to new rest positions (rotations untouched, so the game's animations still apply as authored).
    void moveJoints(const std::map<int, V3>& target) {
        View nv = v(NODE), mv = v(MATRIX);
        for (int i : order) { auto& n = nodes[i]; auto t = target.find(i); V3 d = n.parent >= 0 ? nodes[n.parent].delta : V3{};
            n.delta = t != target.end() ? t->second - n.old.t : d; n.now.t = n.old.t + n.delta;
            V3 l = n.now.t; if (n.parent >= 0) { auto& p = nodes[n.parent].now; l = p.m.inverse() * (n.now.t - p.t); }
            size_t o = i * 128 + 32;
            if (len(n.delta) > 1e-6f || (n.parent >= 0 && len(nodes[n.parent].delta) > 1e-6f)) { nv.wf(o, l.x); nv.wf(o + 4, l.y); nv.wf(o + 8, l.z); }
            float wp[3] = {n.delta.x, n.delta.y, n.delta.z}; for (int k = 0; k < 3; k++) nv.wf(o + 48 + 4 * k, nv.rf(o + 48 + 4 * k) + wp[k]);
            if (n.matrix >= 0 && (size_t)n.matrix < count(MATRIX)) { size_t m = n.matrix * 64ull; for (int r = 0; r < 3; r++) mv.wf(m + 48 + 4 * r, mv.rf(m + 48 + 4 * r) - (mv.rf(m + 4 * r) * wp[0] + mv.rf(m + 16 + 4 * r) * wp[1] + mv.rf(m + 32 + 4 * r) * wp[2])); } }
    }
    Bytes save() {
        Bytes o = head; View w{o, be};
        for (int i = 0; i < SEC_COUNT; i++) { o.resize((o.size() + 63) & ~63ull); w.w32(secHeader(i), (u32)o.size()); w.w32(secHeader(i) + 4, (u32)count(i)); o.insert(o.end(), s[i].begin(), s[i].end()); }
        w.w32(12, (u32)o.size()); return o;
    }
};
bool isGmd(const Bytes& b) { return b.size() >= HEADER && !memcmp(b.data(), "GSGM", 4); }

// ---- Skeleton matching --------------------------------------------------------------------------------------
static int findBone(const Gmd& g, int b) {
    static const char* names[B_RShoulder][2] = {{"ketu_c_n"}, {"kosi_c_n"}, {"mune_c_n"}, {"kubi_c_n"}, {"face_c_n", "kao_c_n"},
        {"kata_#_n"}, {"ude1_#_n", "ude_#_1_n"}, {"ude2_#_n", "ude_#_2_n"}, {"ude3_#_n", "te_#_n"}, {"asi1_#_n"}, {"asi2_#_n"}, {"asi3_#_n"}, {"asi4_#_n"},
        {"oya1_#_n"}, {"oya2_#_n"}, {"oya3_#_n"}, {"hito1_#_n"}, {"hito2_#_n"}, {"hito3_#_n"}, {"naka1_#_n"}, {"naka2_#_n"}, {"naka3_#_n"},
        {"kusu1_#_n"}, {"kusu2_#_n"}, {"kusu3_#_n"}, {"koyu1_#_n"}, {"koyu2_#_n"}, {"koyu3_#_n"}};
    bool right = b >= B_RShoulder;
    for (const char* t : names[right ? b - SIDE : b]) if (t) { std::string s = t; auto h = s.find('#'); if (h != std::string::npos) s[h] = right ? 'r' : 'l'; int i = g.node(s); if (i >= 0) return i; }
    return -1;
}
static bool isHumanoid(const Gmd& g) { for (int b : {B_Hips, B_Spine, B_Chest, B_Head, B_LUpArm, B_LLoArm, B_LHand, B_LThigh, B_LShin, B_LFoot}) if (findBone(g, b) < 0 || (b >= B_LShoulder && findBone(g, b + SIDE) < 0)) return false; return true; }

// The avatar, scaled and posed into the game's rest pose, with its own bone lengths.
struct Fit { const Avatar* A = nullptr; int node[B_Count]; M3 rot[B_Count]; V3 from[B_Count], to[B_Count]; float sx, sz, scale; std::map<int, V3> target;
    V3 flip(V3 v) const { return {v.x * sx, v.y, v.z * sz}; }
    V3 at(int b, V3 v) const { return rot[b] * (flip(v) * scale - from[b]) + to[b]; }
    V3 point(const AVert& a) const { V3 r; for (int k = 0; k < 4; k++) if (a.w[k] > 0) r = r + at(A->body(a.b[k]), a.p) * a.w[k]; return r; }
    V3 dir(const AVert& a) const { V3 r, n = flip(a.n); for (int k = 0; k < 4; k++) if (a.w[k] > 0) r = r + rot[A->body(a.b[k])] * n * a.w[k]; return norm(r); } };

static Fit fitAvatar(const Gmd& g, const Prepared& P) {
    const Avatar& A = P.av; Fit F; F.A = &A; V3 gp[B_Count];
    for (int b = 0; b < B_Count; b++) { F.node[b] = findBone(g, b); if (F.node[b] >= 0) gp[b] = g.nodes[F.node[b]].old.t; }
    // Match left/right and front/back between the two coordinate systems.
    auto sgn = [](float a, float b) { return a * b < 0 ? -1.f : 1.f; };
    F.sx = sgn(gp[B_LThigh].x - gp[B_LThigh + SIDE].x, A.joint[B_LThigh].x - A.joint[B_LThigh + SIDE].x);
    auto fwdG = [&] { return F.node[B_LToes] >= 0 ? gp[B_LToes].z - gp[B_LFoot].z : gp[B_LFoot].z * 0 + 1.f; };
    float fa = 0; if (A.has[B_LToes]) fa = A.joint[B_LToes].z - A.joint[B_LFoot].z; else { float n = 0; for (auto& v : A.verts) if (A.body(v.b[0]) == B_LFoot) { fa += v.p.z - A.joint[B_LFoot].z; n++; } if (n) fa /= n; }
    F.sz = sgn(fwdG(), fa);
    F.scale = P.targetHeight * P.opt.heightAdjust / (A.headTop - A.sole);
    auto J = [&](int b) { return F.flip(A.joint[b]) * F.scale; };
    auto both = [&](int b) { return A.has[b] && F.node[b] >= 0; };
    for (int b = 0; b < B_Count; b++) {
        int p = boneParent(b); while (p >= 0 && !both(p)) p = boneParent(p);
        F.from[b] = A.has[b] ? J(b) : p >= 0 ? F.from[p] : V3{};
        if (b == B_Hips) { F.to[b] = {gp[b].x, F.from[b].y, gp[b].z}; F.rot[b] = {}; continue; }
        // A bone only one side has simply follows its parent.
        if (!both(b)) { F.rot[b] = F.rot[p]; F.to[b] = F.to[p] + F.rot[p] * (F.from[b] - F.from[p]); continue; }
        F.to[b] = F.to[p] + F.rot[p] * (F.from[b] - F.from[p]);
        int L = b >= B_RShoulder ? b - SIDE : b, off = b - L, child = -1;
        if (L == B_LUpArm || L == B_LLoArm || L == B_LThigh || L == B_LShin) child = b + 1;
        else if (L == B_LHand) child = B_LMiddle1 + off;
        else if (L >= B_LThumb1 && (L - B_LThumb1) % 3 < 2) child = b + 1;
        else if (L >= B_LThumb1) { F.rot[b] = F.rot[p]; continue; }
        if (child < 0 || !both(child)) { F.rot[b] = L == B_LHand || L >= B_LThumb1 ? F.rot[p] : M3{}; continue; }
        V3 da = J(child) - J(b), dg = gp[child] - gp[b];
        if (L == B_LHand && both(B_LIndex1 + off) && both(B_LLittle1 + off)) {      // full palm orientation
            auto frame = [](V3 f, V3 s) { M3 m; m.c[0] = norm(f); m.c[2] = norm(cross(f, s)); m.c[1] = cross(m.c[2], m.c[0]); return m; };
            F.rot[b] = frame(dg, gp[B_LLittle1 + off] - gp[B_LIndex1 + off]) * frame(da, J(B_LLittle1 + off) - J(B_LIndex1 + off)).transposed();
        } else { M3 base = L >= B_LThumb1 ? F.rot[p] : M3{}; F.rot[b] = rotBetween(base * da, dg) * base; }
    }
    // Stand on the floor.
    float low = 1e9f, any = 1e9f; for (auto& v : A.verts) { float y = F.point(v).y; int b = A.body(v.b[0]); if (b >= B_RShoulder) b -= SIDE; any = std::min(any, y); if (b == B_LFoot || b == B_LToes) low = std::min(low, y); }
    if (low > 1e8f) low = any;
    for (auto& t : F.to) t.y -= low;
    for (int b = 0; b < B_Count; b++) if (both(b)) F.target[F.node[b]] = F.to[b];
    return F;
}

struct MeshRef { u32 attr, vb, count, triN, triO, listN, listO, node, obj, base, minIdx; };
static MeshRef meshAt(Gmd& g, size_t i) { View v = g.v(MESH); size_t o = i * 64; return {v.r32(o + 4), v.r32(o + 8), v.r32(o + 12), v.r32(o + 16), v.r32(o + 20), v.r32(o + 40), v.r32(o + 44), v.r32(o + 48), v.r32(o + 52), v.r32(o + 56), v.r32(o + 60)}; }
static float rdComp(View v, size_t at, const Comp& c, int k) { return c.fmt == 0 ? v.rf(at + c.off + 4 * k) : c.fmt == 1 ? halfToFloat(v.r16(at + c.off + 2 * k)) : (v.chk(at + c.off + k, 1), v.d[at + c.off + k] / 255.f); }
static void wrComp(View v, size_t at, const Comp& c, int k, float x) { if (k >= c.n) return; if (c.fmt == 0) v.wf(at + c.off + 4 * k, x); else if (c.fmt == 1) v.w16(at + c.off + 2 * k, floatToHalf(x)); else v.d[at + c.off + k] = (u8)std::lround(std::min(1.f, std::max(0.f, x)) * 255); }
static u64 vbFlags(Gmd& g, u32 vb) { View v = g.v(VBUF); size_t o = vb * 32ull; u32 a = v.r32(o + 8), b = v.r32(o + 12); return g.be ? (u64)a << 32 | b : (u64)b << 32 | a; }

float gmdHeight(const Bytes& f) {
    Gmd g(f); if (!isHumanoid(g)) return 0; float hi = -1e9f, lo = 1e9f;
    for (size_t i = 0; i < g.count(VBUF); i++) { Layout L = parseLayout(vbFlags(g, (u32)i)); View b = g.v(VBUF), d{g.s[VDATA], g.vbe}; u32 n = b.r32(i * 32 + 4), o = b.r32(i * 32 + 16), st = b.r32(i * 32 + 24);
        if (!L.weight.n) continue;
        for (u32 k = 0; k < n; k++) { float y = rdComp(d, o + (size_t)k * st, L.pos, 1); hi = std::max(hi, y); lo = std::min(lo, y); } }
    return hi - lo > 1.f ? hi - lo : 0;
}
Bytes convertSkeleton(const Bytes& f, const Prepared& P, const std::string& name) {
    Gmd g(f); if (!isHumanoid(g)) fail("skeleton file does not contain the expected bones");
    g.moveJoints(fitAvatar(g, P).target); Gmd::putStr(g.h(), 16, name); return g.save();
}

// ---- Model rebuild ------------------------------------------------------------------------------------------
struct TexUse { std::string name; int role; };             // role: 0 opaque atlas, 1 alpha atlas, 2 flat normal, 3 neutral multi-map
static Bytes solidDds(u8 r, u8 g, u8 b, u8 a) {
    const int n = 16; Bytes o(128 + n * n * 4); View v{o, false}; memcpy(&o[0], "DDS ", 4); v.w32(4, 124); v.w32(8, 0x100F); v.w32(12, n); v.w32(16, n); v.w32(20, n * 4); v.w32(76, 32); v.w32(80, 0x41); v.w32(88, 32);
    v.w32(92, 0xFF0000); v.w32(96, 0xFF00); v.w32(100, 0xFF); v.w32(104, 0xFF000000); v.w32(108, 0x1000);
    for (int i = 0; i < n * n; i++) { u8* p = &o[128 + i * 4]; p[0] = b; p[1] = g; p[2] = r; p[3] = a; } return o;
}
static int attrTex(Gmd& g, size_t a, int slot) { return (int16_t)g.v(ATTR).r16(a * 128 + 32 + slot * 4 + 2); }

// hasTex(name): the texture lives in this character's own archives, so it can be replaced without touching anyone else.
static Bytes rebuildModel(const Bytes& f, const Prepared& P, bool visible, bool bare, const std::function<bool(const std::string&)>& hasTex, std::vector<TexUse>& uses, Rig& rig) {
    Gmd g(f); const Avatar& A = P.av; Fit F; bool human = isHumanoid(g);
    if (human) { F = fitAvatar(g, P); g.moveJoints(F.target); } else if (visible) fail("model has no humanoid skeleton");
    rig.tag = visible ? P.models++ % TAGS : 0;
    size_t nm = g.count(MESH), na = g.count(ATTR), nv = g.count(VBUF); std::vector<MeshRef> M; for (size_t i = 0; i < nm; i++) M.push_back(meshAt(g, i));
    std::vector<Layout> L; for (size_t i = 0; i < nv; i++) { L.push_back(parseLayout(vbFlags(g, (u32)i))); if (L[i].size != g.v(VBUF).r32(i * 32 + 24)) L[i].weight.n = 0; }
    View vd{g.s[VDATA], g.vbe}, vb = g.v(VBUF), ix = g.v(INDEX);
    auto stride = [&](u32 b) { return (size_t)vb.r32(b * 32ull + 24); };
    auto vertAt = [&](const MeshRef& m, u32 i) { return vb.r32(m.vb * 32ull + 16) + (m.base + (size_t)i) * stride(m.vb); };
    for (auto& m : M) if (m.vb >= nv || m.attr >= na) fail("GMD: bad mesh");

    // Pick the material templates.
    int tpl[2] = {-1, -1}; double best[2] = {-1e9, -1e9};
    if (visible) for (size_t a = 0; a < na; a++) {
        size_t use = 0; bool ok = true; u32 b = 0; for (auto& m : M) if (m.attr == a) { use += m.triN / 3; b = m.vb; if (!L[m.vb].weight.n || L[m.vb].bone.n != 4 || !L[m.vb].normal.n || !L[m.vb].uvs || !m.listN) ok = false; }
        if (!use || !ok) continue; (void)b;
        std::string sh = lower(g.str(SHADER, (int)g.v(ATTR).r32(a * 128 + 8))), di = g.str(TEX, attrTex(g, a, 0)); if (di.empty()) continue;
        auto us = sh.find('_'); char kind = us != std::string::npos && us + 1 < sh.size() ? sh[us + 1] : 'o';
        double sc = std::min<double>(use, 20000) / 20000 + (hasTex(di) ? 20 : 0) - 1.5 * std::count(sh.begin(), sh.end(), '[');
        for (auto w : {"[skin]", "[hair]", "[eye]", "[rd]", "[rt]", "[rs]"}) if (sh.find(w) != std::string::npos) sc -= 3;
        for (int s : {6, 7}) if (attrTex(g, a, s) >= 0) sc -= 2;
        int al = kind == 'b' ? 3 : kind == 'c' ? 2 : kind == 'a' || kind == 'd' || kind == 'm' || kind == 'p' ? 1 : 0;
        if (al) { if (sc + al > best[1]) { best[1] = sc + al; tpl[1] = (int)a; } } else if (sc > best[0]) { best[0] = sc; tpl[0] = (int)a; }
    }
    if (visible && tpl[0] < 0) { tpl[0] = tpl[1]; if (tpl[0] < 0) fail("model has no usable material"); }
    if (visible) for (int k = 0; k < 2; k++) if (tpl[k] >= 0) logf("  %s material: %s", k ? "see-through" : "solid", g.str(SHADER, (int)g.v(ATTR).r32(tpl[k] * 128ull + 8)).c_str());

    // Textures used by the templates.
    auto texture = [&](int attr, int slot, int role, const char* fresh) {
        int t = attrTex(g, attr, slot); std::string n = g.str(TEX, t); if (slot && (n.empty() || !hasTex(n))) return;
        for (auto& u : uses) if (u.name == n && u.role != role && !(u.role < 2 && role < 2)) { if (slot) return; n.clear(); }
        if (!slot && (n.empty() || !hasTex(n))) { n = fresh; size_t c = g.count(TEX), i = 0; while (i < c && g.str(TEX, (int)i) != n) i++; if (i == c) { g.s[TEX].resize((c + 1) * 32); Gmd::putStr(g.v(TEX), c * 32, n); } View av = g.v(ATTR); av.w16(attr * 128ull + 34, (u16)i); }
        for (auto& u : uses) if (u.name == n) { u.role = std::max(u.role, role); return; }
        uses.push_back({n, role});
    };
    if (visible) { texture(tpl[0], 0, 0, "vroid_solid_di"); if (tpl[1] >= 0 && tpl[1] != tpl[0]) texture(tpl[1], 0, 1, "vroid_alpha_di");
        for (int k = 0; k < 2; k++) if (tpl[k] >= 0) { texture(tpl[k], 5, 2, ""); texture(tpl[k], 2, 3, ""); } }

    // Original meshes shrink to a single invisible point: the file keeps the structure the game expects.
    std::vector<Bytes> vout(nv); std::vector<u32> vcount(nv); Bytes iout; Bytes mlist = g.s[MLIST];
    auto pushIx = [&](u32 v) { iout.resize(iout.size() + 2); View{iout, g.be}.w16(iout.size() - 2, (u16)v); };
    struct OM { u32 attr, vb, count, seg[6], listN, listO, node, obj, base, minIdx; }; std::vector<OM> out;
    for (auto& m : M) { size_t st = stride(m.vb); u32 at = vcount[m.vb], n = std::min(3u, m.count);
        for (u32 k = 0; k < n; k++) { size_t s = vertAt(m, m.minIdx); vd.chk(s, st); auto& o = vout[m.vb]; o.insert(o.end(), &vd.d[s], &vd.d[s] + st); } vcount[m.vb] += n;
        OM q{m.attr, m.vb, n, {}, m.listN, m.listO, m.node, m.obj, 0, at};
        for (int k = 0; k < 3; k++) { q.seg[k * 2] = n; q.seg[k * 2 + 1] = (u32)iout.size() / 2; for (u32 j = 0; j < n; j++) pushIx(at + j); } out.push_back(q); }

    V3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
    if (visible) {
        // Which way round does this game wind its triangles?
        long wind = 0; for (auto& m : M) { if (!L[m.vb].normal.n) continue; auto& l = L[m.vb]; for (u32 t = 0; t + 2 < m.triN; t += 3) { V3 p[3], n{}; bool ok = true; for (int k = 0; k < 3; k++) { size_t s = vertAt(m, ix.r16((m.triO + (size_t)t + k) * 2)); if (s + stride(m.vb) > vd.d.size()) { ok = false; break; } p[k] = {rdComp(vd, s, l.pos, 0), rdComp(vd, s, l.pos, 1), rdComp(vd, s, l.pos, 2)}; V3 q{rdComp(vd, s, l.normal, 0), rdComp(vd, s, l.normal, 1), rdComp(vd, s, l.normal, 2)}; if (l.normal.fmt > 1) q = q * 2 - V3{1, 1, 1}; n = n + q; }
                if (ok) { float d = dot(cross(p[1] - p[0], p[2] - p[0]), n); wind += d > 0 ? 1 : d < 0 ? -1 : 0; } } }
        bool reverse = (wind < 0) != (F.sx * F.sz < 0);
        std::vector<V3> pos, nor; pos.reserve(P.mesh.verts.size());
        for (auto& v : P.mesh.verts) { auto& a = A.verts[v.src]; V3 p = F.point(a), n = F.dir(a); if (v.flip) p = p - n * .0008f; /* keep inner faces from flickering through */ pos.push_back(p); nor.push_back(v.flip ? n * -1 : n); bmin = {std::min(bmin.x, p.x), std::min(bmin.y, p.y), std::min(bmin.z, p.z)}; bmax = {std::max(bmax.x, p.x), std::max(bmax.y, p.y), std::max(bmax.z, p.z)}; }
        // Nearest bone both skeletons share, as a game matrix index.
        int mtx[B_Count]; for (int b = 0; b < B_Count; b++) { int q = b; while (q >= 0 && !(A.has[q] && F.node[q] >= 0)) q = boneParent(q); if (q < 0) q = B_Hips; mtx[b] = g.nodes[F.node[q]].matrix; if (mtx[b] < 0) fail("GMD: bone without matrix"); }
        // Swinging joints use a bone slot of their own that names the body bone they hang from.
        auto bone = [&](int b) { return b < B_Count ? mtx[b] : JOINT + b - B_Count; }; auto matrixOf = [&](int s) { return s < JOINT ? s : mtx[A.swing[s - JOINT].bone]; };
        std::map<int, int> dense; auto num = [&](int m) { return dense.emplace(m, (int)dense.size()).first->second; };
        rig.root = num(mtx[B_Hips]); rig.rootPos = F.to[B_Hips];
        for (int b = 0; b < B_Count; b++) if (A.has[b] && F.node[b] >= 0 && !dense.count(mtx[b])) num(mtx[b]);
        rig.bones.resize(dense.size()); for (int b = 0; b < B_Count; b++) { if (!(A.has[b] && F.node[b] >= 0)) continue; int p = boneParent(b); while (p >= 0 && !(A.has[p] && F.node[p] >= 0)) p = boneParent(p);
            bool under = false; if (p >= 0) for (int n = F.node[b]; n >= 0; n = g.nodes[n].parent) under |= n == F.node[p]; int L = b >= B_RShoulder ? b - SIDE : b; rig.bones[num(mtx[b])] = {F.to[b], g.nodes[F.node[b]].old.t, p >= 0 ? num(mtx[p]) : -1, !under, L == B_LFoot ? 2u : L == B_LLoArm || L == B_LHand || L == B_LShin ? 1u : L == B_LUpArm ? 3u : 0u}; }
        int marks[6] = {B_Hips, B_Head, B_LFoot, (int)B_LFoot + SIDE, B_LHand, (int)B_LHand + SIDE}; for (int& b : marks) b = mtx[A.has[b] && F.node[b] >= 0 ? b : (int)B_Hips]; for (int k = 0; k < 6; k++) rig.marks[k] = num(marks[k]);
        std::set<int> shown;      // body bones that some part already uses
        for (auto& c : A.colliders) rig.colliders.push_back({num(mtx[c.bone]), F.at(c.bone, c.a), F.at(c.bone, c.b), c.radius * F.scale, c.inside});
        for (auto& j : A.swing) rig.joints.push_back({F.at(j.bone, j.head), F.at(j.bone, j.tail), j.parent >= B_Count ? j.parent - B_Count : -1, num(mtx[j.bone]), j.stiffness * F.scale, j.drag, j.radius * F.scale, F.flip(j.down) * (j.gravity * F.scale), j.colliders});
        // Part sizes double as fingerprints for finding the parts again while the game draws them.
        const size_t LIST = std::min<size_t>(32, std::max<size_t>(26, P.listMax));
        std::set<u32> sizes; const u32 mark = rig.tag * 3, STEP = TAGS * 3;      // every model has its own remainder, so parts of two outfits are never mixed up
        bool wide = g.h().r32(FLAGS + 20) & 0x80000000u;
        // One holder object per level of detail ("[l0]name", "[l1]name", ...).
        std::map<std::string, std::pair<u32, std::pair<u32, u32>>> holders;
        for (auto& m : M) if (m.listN) { std::string n = g.nodes.at(m.node).name, key; if (!n.compare(0, 2, "[l")) key = n.substr(0, n.find(']') + 1); auto& h = holders[key]; if (m.count >= h.first) h = {m.count, {m.node, m.obj}}; }

        // Every list also names all bones between its own ones and the hips, and both legs: with that it can be corrected all by itself.
        std::vector<int> matrixNo(dense.size()); for (auto& d : dense) matrixNo[d.second] = d.first;
        auto chain = [&](std::set<int>& s, int m) { for (int i = num(m); i >= 0; i = rig.bones[i].parent) s.insert(matrixNo[i]); };
        std::set<int> always(marks, marks + 6); for (int k : {0, 2, 3}) chain(always, marks[k]);
        for (int kind = 0; kind < 2; kind++) {
            std::vector<OutTri> tris; for (auto& t : kind ? P.mesh.alpha : P.mesh.opaque) if (!bare || !P.top.count(t.mat)) tris.push_back(t); if (tris.empty()) continue;
            int a = tpl[kind] >= 0 ? tpl[kind] : tpl[0]; const MeshRef* ref = nullptr; for (auto& m : M) if ((int)m.attr == a && (!ref || m.count > ref->count)) ref = &m;
            const Layout& l = L[ref->vb]; size_t st = stride(ref->vb);
            // Everything the avatar does not define (vertex colours, extra UVs...) uses the template's median value.
            Bytes proto(st); { View pv{proto, g.vbe}; auto med = [&](const Comp& c) { for (int k = 0; k < c.n; k++) { std::vector<float> s; for (u32 i = 0; i < ref->count; i += 1 + ref->count / 500) s.push_back(rdComp(vd, vertAt(*ref, ref->minIdx + i), c, k)); if (s.empty()) return; std::nth_element(s.begin(), s.begin() + s.size() / 2, s.end()); wrComp(pv, 0, c, k, s[s.size() / 2]); } };
                med(l.pos); med(l.normal); med(l.tangent); med(l.unk); med(l.c0); med(l.c1); for (int i = 0; i < l.uvs; i++) med(l.uv[i]); }
            size_t t = 0;
            while (t < tris.size()) {          // batches of at most 32 bones and 65k vertices
                std::vector<int> pal; std::set<int> body = always; int swings = 0; std::map<u32, u32> remap; std::vector<u32> vs, idx;
                for (; t < tris.size(); t++) { std::vector<int> add; int nv2 = 0;
                    for (u32 v : tris[t].v) { if (!remap.count(v)) nv2++; auto& q = A.verts[P.mesh.verts[v].src]; for (int k = 0; k < 4; k++) if (q.w[k] > 0) { int s = bone(q.b[k]); for (int m : {matrixOf(s), s}) if (std::find(pal.begin(), pal.end(), m) == pal.end() && std::find(add.begin(), add.end(), m) == add.end()) add.push_back(m); } }
                    std::set<int> more = body; int sw = swings; for (int m : add) if (m < JOINT) chain(more, m); else sw++;
                    if (more.size() + sw + 4 > LIST || vs.size() + nv2 > 60000) { if (!idx.empty()) break; more = std::set<int>(marks, marks + 6); for (int m : add) if (m < JOINT) more.insert(m); if (more.size() + sw + 4 > LIST) fail("a triangle hangs from too many bones"); } body = std::move(more); swings = sw;
                    pal.insert(pal.end(), add.begin(), add.end());
                    for (int k = 0; k < 3; k++) { u32 v = tris[t].v[reverse ? 2 - k : k]; auto r = remap.emplace(v, (u32)vs.size()); if (r.second) vs.push_back(v); idx.push_back(r.first->second); } }
                while (idx.size() % STEP != mark || sizes.count((u32)idx.size())) idx.insert(idx.end(), 3, idx.back()); sizes.insert((u32)idx.size());
                // Unused slots carry the remaining body bones, so that the whole pose can be read while the game draws.
                for (int s : pal) shown.insert(matrixOf(s)); for (int m : body) if (!always.count(m) || std::find(marks, marks + 6, m) == marks + 6) if (std::find(pal.begin(), pal.end(), m) == pal.end()) pal.push_back(m);
                for (auto& d : dense) if (body.size() + swings + 4 < LIST && !shown.count(d.first) && !body.count(d.first)) { auto more = body; chain(more, d.first); if (more.size() + swings + 4 > LIST) continue; for (int m : more) if (!body.count(m)) { pal.push_back(m); shown.insert(m); } body = std::move(more); }
                // Every list begins with six marker bones and then repeats four of them, never the same one twice in a row. Which ones is
                // the part's number (750 of them). At the start, because then neither another part nor another offset can look the same.
                { std::vector<int> all(marks, marks + 6); int i = (int)((rig.tag * 50 + rig.batches.size()) % 750), a = i % 6; all.push_back(marks[a]); i /= 6; for (int k = 0; k < 3; k++, i /= 5) { a = (a + 1 + i % 5) % 6; all.push_back(marks[a]); }
                    for (int m : pal) if (std::find(marks, marks + 6, m) == marks + 6) all.push_back(m); pal = std::move(all); }
                u32 listO = (u32)mlist.size(); if (wide) { mlist.resize(listO + 2 + 2 * pal.size()); View w{mlist, g.be}; w.w16(listO, (u16)pal.size()); for (size_t i = 0; i < pal.size(); i++) w.w16(listO + 2 + 2 * i, (u16)matrixOf(pal[i])); } else { mlist.push_back((u8)pal.size()); for (int p : pal) mlist.push_back((u8)matrixOf(p)); }
                u32 base = vcount[ref->vb]; auto& o = vout[ref->vb]; size_t at = o.size(); o.resize(at + vs.size() * st); View w{o, g.vbe}; vcount[ref->vb] += (u32)vs.size();
                for (u32 v : vs) { auto& mv = P.mesh.verts[v]; auto& q = A.verts[mv.src]; memcpy(&o[at], proto.data(), st);
                    float p[3] = {pos[v].x, pos[v].y, pos[v].z}, uv[2] = {mv.u, mv.v}; V3 n = nor[v], tg = norm(cross(std::fabs(n.y) < .9f ? V3{0, 1, 0} : V3{1, 0, 0}, n)); float nn[3] = {n.x, n.y, n.z}, tt[3] = {tg.x, tg.y, tg.z};
                    for (int k = 0; k < 3; k++) { wrComp(w, at, l.pos, k, p[k]); wrComp(w, at, l.normal, k, l.normal.fmt > 1 ? nn[k] * .5f + .5f : nn[k]); if (l.tangent.n) wrComp(w, at, l.tangent, k, l.tangent.fmt > 1 ? tt[k] * .5f + .5f : tt[k]); }
                    for (int k = 0; k < 2; k++) wrComp(w, at, l.uv[0], k, uv[k]);
                    // Merge weights per matrix, then quantise so they still sum to exactly 1.
                    int bi[4] = {}, c = 0; float bw[4] = {}; for (int k = 0; k < 4; k++) if (q.w[k] > 0) { int m = bone(q.b[k]), s = (int)(std::find(pal.begin(), pal.end(), m) - pal.begin()), j = 0; while (j < c && bi[j] != s) j++; if (j == c) bi[c++] = s; bw[j] += q.w[k]; }
                    int iw[4], sum = 0, big = 0; for (int k = 0; k < 4; k++) { iw[k] = (int)std::lround(bw[k] * 255); sum += iw[k]; if (bw[k] > bw[big]) big = k; } iw[big] += 255 - sum;
                    for (int k = 0; k < 4; k++) { wrComp(w, at, l.weight, k, iw[k] / 255.f); o[at + l.bone.off + k] = (u8)bi[k]; }
                    at += st; }
                OM om{(u32)a, ref->vb, (u32)vs.size(), {}, (u32)pal.size(), listO, 0, 0, base, 0};
                om.seg[0] = (u32)idx.size(); om.seg[1] = (u32)iout.size() / 2; for (u32 i : idx) pushIx(i);
                om.seg[3] = (u32)iout.size() / 2; u32 n = 0; auto put = [&](u32 i) { pushIx(i); n++; };
                for (size_t i = 0; i < idx.size(); i += 3) { u32 x = idx[i], y = idx[i + 1], z = idx[i + 2]; if (i) { put(idx[i - 1] == 0xFFFFFFFF ? 0 : View{iout, g.be}.r16(iout.size() - 2)); if ((n + 1) & 1) std::swap(x, y); put(x); } put(x); put(y); put(z); }
                om.seg[2] = n; om.seg[5] = (u32)iout.size() / 2; n = 0;
                for (size_t i = 0; i < idx.size(); i += 3) { if (i) put(0xFFFF); put(idx[i]); put(idx[i + 1]); put(idx[i + 2]); }
                om.seg[4] = n; { RigBatch rb{{om.seg[0], om.seg[2], om.seg[4]}, {}, {}}; for (int s : pal) rb.slot.push_back(s < JOINT ? num(s) : s); rig.batches.push_back(rb); }
                for (auto& h : holders) { om.node = h.second.second.first; om.obj = h.second.second.second; out.push_back(om); }
            }
        }
        logf("  %zu parts, %zu swinging joints", rig.batches.size(), rig.joints.size());
    }

    // Write everything back. Meshes must be grouped by material.
    std::stable_sort(out.begin(), out.end(), [](const OM& a, const OM& b) { return a.attr < b.attr; });
    size_t no = g.count(OBJ); std::vector<std::vector<u32>> draw(no); g.s[MESH].assign(out.size() * 64, 0); View mv = g.v(MESH), av = g.v(ATTR);
    for (size_t a = 0; a < na; a++) { u32 c = 0, first = 0; for (size_t i = 0; i < out.size(); i++) if (out[i].attr == a && !c++) first = (u32)i; av.w32(a * 128 + 12, first); av.w32(a * 128 + 16, c); }
    for (size_t i = 0; i < out.size(); i++) { auto& m = out[i]; u32 q[16] = {(u32)i, m.attr, m.vb, m.count, m.seg[0], m.seg[1], m.seg[2], m.seg[3], m.seg[4], m.seg[5], m.listN, m.listO, m.node, m.obj, m.base, m.minIdx}; for (int k = 0; k < 16; k++) mv.w32(i * 64 + 4 * k, q[k]); if (m.obj >= no) fail("GMD: bad object"); draw[m.obj].push_back((u32)i); }
    Bytes dl; View ov = g.v(OBJ); V3 c = (bmin + bmax) * .5f, e = (bmax - bmin) * .5f;
    auto box = [&](View v, size_t o) { float b[12] = {c.x, c.y, c.z, len(e), e.x, e.y, e.z, 0, 0, 0, 0, 1}; for (int k = 0; k < 12; k++) v.wf(o + 4 * k, b[k]); };
    for (size_t i = 0; i < no; i++) { size_t at = dl.size(); ov.w32(i * 64 + 12, (u32)at); dl.resize(at + 4 + 4 * draw[i].size()); View d{dl, g.be}; d.w16(at, (u16)draw[i].size()); for (size_t k = 0; k < draw[i].size(); k++) { d.w16(at + 4 + 4 * k, (u16)out[draw[i][k]].attr); d.w16(at + 6 + 4 * k, (u16)draw[i][k]); } if (visible) box(ov, i * 64 + 16); }
    if (visible) box(g.h(), OVERALL);
    Bytes vall; for (size_t b = 0; b < nv; b++) { while (vall.size() & 15) vall.push_back(0); vb.w32(b * 32 + 4, vcount[b]); vb.w32(b * 32 + 16, (u32)vall.size()); vb.w32(b * 32 + 20, (u32)vout[b].size()); vall.insert(vall.end(), vout[b].begin(), vout[b].end()); }
    g.s[VDATA] = std::move(vall); g.s[INDEX] = std::move(iout); g.s[DRAW] = std::move(dl); g.s[MLIST] = std::move(mlist);
    return g.save();
}

std::vector<int> convertCharacter(std::vector<Par*>& pars, const Prepared& P, Bytes& physics, bool bare) {
    struct Item { int par, file; Bytes data; bool full; size_t verts; }; std::vector<Item> items; std::set<int> changed;
    for (size_t p = 0; p < pars.size(); p++) for (size_t i = 0; i < pars[p]->files.size(); i++) if (endsWith(lower(pars[p]->files[i].name), ".gmd")) {
        Item it{(int)p, (int)i, pars[p]->read(i), false, 0}; if (!isGmd(it.data)) continue; Gmd g(it.data); if (!g.count(MESH)) continue;
        std::set<int> used; for (size_t m = 0; m < g.count(MESH); m++) { MeshRef r = meshAt(g, m); it.verts += r.count; bool wide = g.h().r32(FLAGS + 20) & 0x80000000u; View l = g.v(MLIST); for (u32 k = 0; k < r.listN; k++) { size_t o = wide ? r.listO + 2 + 2ull * k : r.listO + 1ull + k; l.chk(o, 1); used.insert(wide ? l.r16(o) : l.d[o]); } }
        if (isHumanoid(g)) { it.full = true; for (int b : {B_LLoArm, B_LShin}) if (!used.count(g.nodes[findBone(g, b)].matrix)) it.full = false; if (!it.full) it.verts += 1; else it.verts += 1u << 30; } else it.verts = 0;
        items.push_back(std::move(it)); }
    if (items.empty()) return {};
    auto top = std::max_element(items.begin(), items.end(), [](auto& a, auto& b) { return a.verts < b.verts; }); if (!top->verts) fail("no humanoid model in this folder"); top->full = true;
    auto where = [&](const std::string& n) { for (size_t p = 0; p < pars.size(); p++) { int i = pars[p]->find(n + ".dds"); if (i >= 0) return std::make_pair((int)p, i); } return std::make_pair(-1, -1); };
    auto has = [&](const std::string& n) { return where(n).first >= 0; }; std::vector<TexUse> uses; int texPar = top->par; std::string beside = pars[top->par]->files[top->file].name;
    for (auto& it : items) { logf(" %s: %s", pars[it.par]->files[it.file].name.c_str(), it.full ? "avatar" : "hidden"); Rig rig; pars[it.par]->replace(it.file, rebuildModel(it.data, P, it.full, bare, has, uses, rig)); if (!rig.joints.empty()) rig.save(physics); changed.insert(it.par); }
    for (auto& u : uses) { Bytes d = u.role == 0 ? P.atlas.opaque : u.role == 1 ? P.atlas.alpha : u.role == 2 ? solidDds(128, 128, 255, 128) : solidDds(0, 255, 0, 255);
        auto w = where(u.name); if (w.first >= 0) { pars[w.first]->replace(w.second, std::move(d)); changed.insert(w.first); } else pars[texPar]->add(u.name + ".dds", std::move(d), pars[texPar]->find(beside)); }
    return {changed.begin(), changed.end()};
}
