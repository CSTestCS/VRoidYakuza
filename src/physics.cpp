#include "physics.h"
#include <algorithm>
static void put(Bytes& o, const void* p, size_t n) { o.insert(o.end(), (const u8*)p, (const u8*)p + n); }
template <class T> static void put(Bytes& o, const T& v) { put(o, &v, sizeof v); }
template <class T> static void get(const Bytes& b, size_t& at, T& v) { if (at > b.size() || b.size() - at < sizeof v) fail("damaged physics data"); memcpy(&v, &b[at], sizeof v); at += sizeof v; }
static u32 num(const Bytes& b, size_t& at) { u32 n; get(b, at, n); if (n > 100000) fail("damaged physics data"); return n; }
static void putInts(Bytes& o, const std::vector<int>& v) { put(o, (u32)v.size()); for (int i : v) put(o, i); }
static std::vector<int> ints(const Bytes& b, size_t& at) { std::vector<int> v(num(b, at)); for (int& i : v) get(b, at, i); return v; }
void Rig::save(Bytes& o) const {
    put(o, (u32)bones.size()); for (auto& b : bones) put(o, b); put(o, marks); put(o, root); put(o, rootPos);
    put(o, (u32)colliders.size()); for (auto& c : colliders) put(o, c);
    put(o, (u32)joints.size()); for (auto& j : joints) { put(o, j.head); put(o, j.tail); put(o, j.parent); put(o, j.bone); put(o, j.stiffness); put(o, j.drag); put(o, j.radius); put(o, j.gravity); putInts(o, j.colliders); }
    put(o, (u32)batches.size()); for (auto& b : batches) { put(o, b.count); putInts(o, b.slot); }
}
Rig Rig::load(const Bytes& b, size_t& at) {
    Rig r; auto bad = [] { fail("damaged physics data"); }; r.bones.resize(num(b, at)); for (size_t i = 0; i < r.bones.size(); i++) { get(b, at, r.bones[i]); if (r.bones[i].parent >= (int)i || r.bones[i].parent < -1) bad(); } get(b, at, r.marks); get(b, at, r.root); get(b, at, r.rootPos); auto bone = [&](int i) { if (i < 0 || (size_t)i >= r.bones.size()) bad(); }; bone(r.root);
    r.colliders.resize(num(b, at)); for (auto& c : r.colliders) { get(b, at, c); bone(c.bone); }
    r.joints.resize(num(b, at)); for (size_t i = 0; i < r.joints.size(); i++) { auto& j = r.joints[i]; get(b, at, j.head); get(b, at, j.tail); get(b, at, j.parent); get(b, at, j.bone); get(b, at, j.stiffness); get(b, at, j.drag); get(b, at, j.radius); get(b, at, j.gravity); j.colliders = ints(b, at);
        bone(j.bone); if (j.parent >= (int)i || j.parent < -1) bad(); for (int c : j.colliders) if (c < 0 || (size_t)c >= r.colliders.size()) bad(); }
    r.batches.resize(num(b, at)); for (auto& q : r.batches) { get(b, at, q.count); q.slot = ints(b, at); if (q.slot.empty() || q.slot.size() > 32) bad(); for (int s : q.slot) { if (s >= JOINT) { if ((size_t)(s - JOINT) >= r.joints.size()) bad(); } else bone(s); }
        auto body = [&](int s) { return s >= JOINT ? r.joints[s - JOINT].bone : s; }; for (size_t i = 0; i < q.slot.size(); i++) { size_t k = 0; while (body(q.slot[k]) != body(q.slot[i])) k++; q.same.push_back((int)k); } for (int m = 0; m < 6; m++) for (size_t i = q.slot.size(); i-- > 0;) if (q.slot[i] == r.marks[m]) q.mark[m] = (int)i; }
    return r;
}

// Layouts: 0 = three rows of four; 1 = four rows of four; 2 = four columns of four (translation in the last register).
size_t matrixStride(int l) { return l == 0 ? 12 : 16; }
Xf readMatrix(const float* f, int l) { Xf x; if (l == 2) { for (int c = 0; c < 3; c++) x.m.c[c] = {f[c * 4], f[c * 4 + 1], f[c * 4 + 2]}; x.t = {f[12], f[13], f[14]}; } else { for (int c = 0; c < 3; c++) x.m.c[c] = {f[c], f[4 + c], f[8 + c]}; x.t = {f[3], f[7], f[11]}; } return x; }
void writeMatrix(float* f, int l, const Xf& x) {
    if (l == 2) { for (int c = 0; c < 3; c++) { f[c * 4] = x.m.c[c].x; f[c * 4 + 1] = x.m.c[c].y; f[c * 4 + 2] = x.m.c[c].z; } f[12] = x.t.x; f[13] = x.t.y; f[14] = x.t.z; }
    else { for (int c = 0; c < 3; c++) { f[c] = x.m.c[c].x; f[4 + c] = x.m.c[c].y; f[8 + c] = x.m.c[c].z; } f[3] = x.t.x; f[7] = x.t.y; f[11] = x.t.z; } }
static bool rigid(const float* f, int l) {
    if (l == 1 && (f[12] != 0 || f[13] != 0 || f[14] != 0 || f[15] != 1)) return false;
    float a = f[0] * f[0] + f[1] * f[1] + f[2] * f[2], b = f[4] * f[4] + f[5] * f[5] + f[6] * f[6]; if (!(a > .1f && a < 10) || !(std::fabs(a - b) < .04f * a)) return false;
    float c = f[8] * f[8] + f[9] * f[9] + f[10] * f[10]; if (!(std::fabs(a - c) < .04f * a)) return false;
    float x = f[0] * f[4] + f[1] * f[5] + f[2] * f[6], y = f[0] * f[8] + f[1] * f[9] + f[2] * f[10], z = f[4] * f[8] + f[5] * f[9] + f[6] * f[10]; float e = .02f * a; if (!(std::fabs(x) < e && std::fabs(y) < e && std::fabs(z) < e)) return false;
    Xf m = readMatrix(f, l); return std::fabs(m.t.x) < 1e6f && std::fabs(m.t.y) < 1e6f && std::fabs(m.t.z) < 1e6f;
}
bool isPalette(const float* f, size_t n, const RigBatch& b, const Palette& p) {
    size_t k = b.slot.size(), s = matrixStride(p.layout); int l = p.layout; f += p.at; if (p.at > n || s * k > n - p.at || !rigid(f, l)) return false;
    if (l == 2 && !(f[3] == 0 && f[7] == 0 && f[11] == 0)) return false;
    // A bind pose at the origin looks the same in rows and columns, so it is left alone.
    if (l) { bool moved = false; for (size_t i = 0; i < k; i++) { const float* m = f + s * i; moved |= m[3] != 0 || m[7] != 0 || m[11] != 0 || m[12] != 0 || m[13] != 0 || m[14] != 0; } if (!moved) return false; }
    // Slots that name the same body bone must hold the very same matrix: this is what makes the match certain.
    for (size_t i = 1; i < k; i++) { const float* m = f + s * i; if (!rigid(m, l) || (b.same[i] != (int)i && memcmp(m, f + s * b.same[i], s * 4))) return false; }
    // Different bones that all hold one matrix: a model that is not animated yet. Nothing to correct, and any other list would look alike.
    bool distinct = false, differ = false; for (size_t i = 1; i < k; i++) { distinct |= b.same[i] == (int)i; differ |= memcmp(f + s * i, f, s * 4) != 0; } if (distinct && !differ) return false;
    // The markers are far apart on the body and never turn alike; in a list read from the wrong place they do.
    for (int x = 0; x < 6; x++) for (int y = 0; y < x; y++) if (b.mark[x] >= 0 && b.mark[y] >= 0 && b.same[b.mark[x]] != b.same[b.mark[y]] && !memcmp(f + s * b.mark[x], f + s * b.mark[y], s * 4)) return false;
    // The four repeats after the markers name the part: they must match their own marker and no other.
    for (size_t i = 6; k > 9 && i < 10; i++) for (int m : b.mark) if (m >= 0 && b.same[m] != b.same[i] && !memcmp(f + s * m, f + s * i, s * 4)) return false; return true;
}
bool isNamed(const float* f, size_t n, const RigBatch& b, int l, int& odd) {
    size_t k = b.slot.size(), s = matrixStride(l); odd = -1; if (k < 10 || s * k > n) return false; for (size_t i = 0; i < s * k; i++) if (!(std::fabs(f[i]) < 1e6f)) return false;
    for (size_t i = 1; i < k; i++) if (b.same[i] != (int)i && memcmp(f + s * i, f + s * b.same[i], s * 4)) return false;
    for (int x : b.mark) if (x < 0) return false; for (int x = 0; x < 6; x++) for (int y = 0; y < 6; y++) if (b.same[b.mark[x]] != b.same[b.mark[y]] && !memcmp(f + s * b.mark[x], f + s * b.mark[y], s * 4)) return false;
    for (size_t i = 6; i < 10; i++) for (int m : b.mark) if (b.same[m] != b.same[i] && !memcmp(f + s * m, f + s * i, s * 4)) return false;
    Xf hips = readMatrix(f, l); for (auto& c : hips.m.c) if (!(len(c) > .3f && len(c) < 3)) return false; for (size_t i = 0; i < k && odd < 0; i++) if (!rigid(f + s * i, l)) odd = (int)i; return true;
}
bool findPalette(const float* f, size_t n, const RigBatch& b, size_t from, Palette& out) {
    for (size_t at = from; at + 12 * b.slot.size() <= n; at += 4) { if (!(std::fabs(f[at]) < 4)) continue; for (int l = 0; l < 3; l++) if (isPalette(f, n, b, {at, l})) { out = {at, l}; return true; } }
    return false;
}

Sim::Sim(Rig r) : rig(std::move(r)) { st.resize(rig.joints.size()); local.resize(rig.joints.size()); size_t n = rig.bones.size(); pose.resize(n); good.resize(n); fix.resize(n); shape.resize(n); seen.resize(n); from.resize(n); fromSeen.resize(n); }
void Sim::begin() { if (!current) std::fill(seen.begin(), seen.end(), 0); for (auto& s : st) s.done = false; rootDone = false; any = false; stepKey = 0; }
void Sim::use(u64 key) {
    any = true; if (key == current) return; if (others.size() > 11) others.erase(others.begin()); others.push_back({current, pose, seen}); current = key;
    for (size_t i = 0; i < others.size(); i++) if (others[i].key == key) { pose = std::move(others[i].pose); seen = std::move(others[i].seen); others.erase(others.begin() + i); return; } std::fill(seen.begin(), seen.end(), 0);
}
bool Sim::complete() const { if (!seen[rig.root]) return false; for (size_t i = 0; i < seen.size(); i++) if (seen[i] && rig.bones[i].parent >= 0 && !seen[rig.bones[i].parent]) return false; return true; }

// Only the turning of each bone is taken from the game. Where the joints are follows from the avatar's own bone lengths alone,
// so neither the original character's build nor where the hands ought to be has any influence.
void Sim::settle() {
    size_t n = rig.bones.size(); for (size_t i = 0; i < n; i++) if (seen[i]) good[i] = pose[i]; for (auto& f : fix) f = {}; std::fill(shape.begin(), shape.end(), 0);
    if (!opt.proportions || !seen[rig.root]) return;
    // Bones this pose has no matrix for yet: as in the last complete pose, carried along by the hips.
    const bool full = complete(); if (!whole.empty()) { M3 q = whole[rig.root].m.inverse(); Xf by{pose[rig.root].m * q, {}}; by.t = pose[rig.root].t - by.m * whole[rig.root].t; for (size_t i = 0; i < n; i++) if (!seen[i]) pose[i] = by * whole[i]; } if (full) { if (whole.empty()) for (size_t i = 0; i < n; i++) if (!seen[i]) pose[i] = pose[rig.bones[i].parent]; whole = pose; }
    const bool guess = !whole.empty(); int far = 0, rest = 0, all = 0; for (size_t i = 0; i < n; i++) { auto& b = rig.bones[i]; if ((b.kind != 1 && b.kind != 2) || b.parent < 0 || !seen[i] || !seen[b.parent]) continue; all++; far += len(pose[i] * b.avatar - pose[b.parent] * b.avatar) > .004f; rest += len(pose[i] * b.original - pose[b.parent] * b.original) > .004f; }
    if (all >= 4 && (far * 2 > all || rest * 2 > all)) { float v = far * 2 > all ? 1.f : 0.f; foreign = votes++ ? foreign + (v - foreign) * .3f : v; if (foreign > .5f && v > 0) ownRest = rest * 4 < all; } if (votes) skeleton = foreign > .5f ? 1 + ownRest : 0;
    auto old = [&](const RigBone& b) { return skeleton ? b.original : b.avatar; };                     // the skeleton the game moves
    std::vector<V3> J(n); float low = 1e9f, want = 1e9f, size = len(pose[rig.root].m.c[1]); V3 arm[2][2]; int arms = 0; scales[0] = 1e9f; scales[1] = 0;
    for (size_t i = 0; i < n; i++) { auto& b = rig.bones[i]; int p = b.parent; if (!seen[i] && !guess) { if (p >= 0) good[i] = good[p]; continue; }
        const Xf& S = pose[i]; V3 K = S * (skeleton == 2 ? b.original : b.avatar);                     // where the game put the joint
        J[i] = p < 0 ? K + S.m * (b.avatar - old(b)) : good[p] * b.avatar;
        for (int k = 0; k < 3; k++) { float l = len(S.m.c[k]); scales[0] = std::min(scales[0], l); scales[1] = std::max(scales[1], l); good[i].m.c[k] = norm(S.m.c[k]) * size; }
        { V3 c[3]; float l[3]; for (int k = 0; k < 3; k++) { l[k] = len(S.m.c[k]); c[k] = norm(S.m.c[k]); } bool thin = false, bent = false; for (int k = 0; k < 3; k++) { thin |= !(l[k] > .05f * size); bent |= std::fabs(l[k] - l[(k + 1) % 3]) > .02f * size || std::fabs(dot(c[k], c[(k + 1) % 3])) > .02f; }
          if (thin || bent) { shape[i] = thin ? 2 : 1; if (thin && p >= 0) good[i].m = good[p].m; else { V3 y = c[1], x = norm(c[0] - y * dot(c[0], y)), z = cross(x, y); if (dot(z, c[2]) < 0) z = z * -1; good[i].m.c[0] = x * size; good[i].m.c[1] = y * size; good[i].m.c[2] = z * size; } } }      // what hangs from it turns with it but is not stretched itself
        good[i].t = J[i] - good[i].m * b.avatar;
        if (b.kind == 2) { low = std::min(low, J[i].y - b.avatar.y * size); want = std::min(want, K.y - old(b).y * size); } if (b.kind == 3 && arms < 2) { arm[arms][0] = K; arm[arms][1] = b.avatar; shoulders[1] = arms ? len(J[i] - armAt) : 0; armAt = J[i]; arms++; } }
    if (arms == 2) { shoulders[0] = len(arm[0][0] - arm[1][0]); shoulders[2] = len(arm[0][1] - arm[1][1]) * size; }
    float up = low < 1e8f ? std::min(.5f, std::max(-.5f, want - low)) : 0;                           // the lower foot keeps its height above the ground
    for (size_t i = 0; i < n; i++) { good[i].t.y += up; if (seen[i] && !shape[i]) { M3 q = pose[i].m.inverse(); fix[i] = {q * good[i].m, q * (good[i].t - pose[i].t)}; } }
}
void Sim::advance(float dt) {
    if (!any) { idle += dt; return; }
    settle(); if (!opt.swing) return;
    if (idle > .25) { for (auto& s : st) s.live = false; rootSeen = false; drift = {}; last = 0; } idle = 0; steps++;
    // The time measured between two frames wavers far more than the game's own animation does, and passing that on makes hair and
    // cloth tremble. So the simulation runs at the average pace; only a lasting change of the frame rate changes it.
    if (!rootDone) { dt = std::min(std::max(dt, .0005f), .1f); pace = pace > 0 ? pace + (std::min(dt, pace * 2) - pace) * .06f : dt; step = pace; } dt = step; int R = rig.root;
    if (!rootDone) { shift = {}; haveTurn = false; relative = opt.movement <= 0; }
    if (seen[R] && !rootDone) { rootDone = true; V3 now = good[R] * rig.rootPos, was = rootPrev * rig.rootPos;
        if (rootSeen) { V3 d = now - was; if (len(d) > 1) { for (auto& s : st) s.live = false; drift = {}; }
            else if (relative) { M3 inv = rootPrev.m.inverse(); turn.m = good[R].m * inv; turn.t = good[R].t - turn.m * rootPrev.t; haveTurn = true; }
            // Steady walking or running mostly carries the hair along; bobbing, starts and stops still move it.
            // What is left for it to feel is an even pace, however uneven the steps from picture to picture are.
            else { float a = 1 - std::exp(-dt / .2f); drift = drift + (d * (1 / dt) - drift) * a; V3 go = drift * dt; float g = dot(go, go);
                shift = go * ((g > 1e-10f ? std::min(1.6f, std::max(.4f, dot(d, go) / g)) : 1) - std::min(1.f, opt.movement)); } }
        rootPrev = good[R]; rootSeen = true; }
    int n = std::max(1, (int)std::ceil(dt * 60 - .3f)); float h = dt / n, k = h * 60;
    std::vector<int> todo; for (size_t i = 0; i < rig.joints.size(); i++) if (!st[i].done && seen[rig.joints[i].bone]) todo.push_back((int)i);
    // Between two pictures the body moves evenly too, instead of jumping ahead in the first of several steps.
    std::vector<char> moves(from.size()); std::vector<Xf> between(from.size());
    for (int i : todo) { int b = rig.joints[i].bone; moves[b] = fromSeen[b] && st[i].live && len(from[b] * rig.bones[b].avatar - good[b] * rig.bones[b].avatar) < 1; }
    for (size_t b = 0; b < from.size(); b++) if (moves[b]) { if (haveTurn) { from[b].t = turn * from[b].t; from[b].m = turn.m * from[b].m; } else from[b].t = from[b].t + shift; }
    for (int it = 0; it < n; it++) { const float part = (it + 1.f) / n; for (size_t b = 0; b < from.size(); b++) { between[b] = good[b]; if (!moves[b] || it + 1 == n) continue; const Xf &A = from[b], &B = good[b]; Xf& C = between[b]; float size = len(B.m.c[1]);
            V3 x = norm(A.m.c[0] * (1 - part) + B.m.c[0] * part), y = A.m.c[1] * (1 - part) + B.m.c[1] * part; y = norm(y - x * dot(x, y)); V3 z = cross(x, y); if (dot(cross(B.m.c[0], B.m.c[1]), B.m.c[2]) < 0) z = z * -1; C.m.c[0] = x * size; C.m.c[1] = y * size; C.m.c[2] = z * size;
            V3 at = (A * rig.bones[b].avatar) * (1 - part) + (B * rig.bones[b].avatar) * part; C.t = at - C.m * rig.bones[b].avatar; }
      for (int i : todo) {
        auto& j = rig.joints[i]; auto& s = st[i];
        const Xf& body = between[j.bone]; const Xf& P = j.parent >= 0 ? st[j.parent].skin : body; float size = len(body.m.c[1]);
        V3 head = P * j.head, rest = P.m * (j.tail - j.head); float L = len(rest); V3 axis = norm(rest);
        if (!s.live || len(head - s.head) > 1) { s.cur = s.prev = head + rest; s.live = true; }
        else if (!it) { if (haveTurn) { s.cur = turn * s.cur; s.prev = turn * s.prev; } else { s.cur = s.cur + shift; s.prev = s.prev + shift; } }
        s.head = head; float was = it ? h : last > 0 ? last : h, ratio = std::min(2.f, std::max(.5f, h / was));
        V3 down = relative ? body.m * j.gravity * (1 / std::max(size, .01f)) : j.gravity;
        V3 next = s.cur + (s.cur - s.prev) * (std::pow(1 - j.drag, k) * ratio) + (axis * (j.stiffness / std::max(.05f, opt.strength)) + down) * (h * k * size);
        auto hold = [&] { V3 d = next - head; next = head + (len(d) > 1e-6f ? norm(d) : axis) * L; }; hold();
        for (int ci : j.colliders) { auto& c = rig.colliders[ci]; if (!seen[c.bone] && whole.empty()) continue; const Xf& B = moves[c.bone] ? between[c.bone] : good[c.bone]; float cs = len(B.m.c[1]); V3 a = B * c.a, ab = B * c.b - a, d = next - a; float q = dot(ab, ab);
            if (q > 1e-12f) d = d - ab * std::min(1.f, std::max(0.f, dot(ab, d) / q)); float l = len(d); if (l < 1e-6f) continue;
            float gap = c.inside ? c.radius * cs - j.radius * size - l : l - (c.radius * cs + j.radius * size); if (gap < 0) { next = next + d * ((c.inside ? gap : -gap) / l); hold(); } }
        if (!(dot(next, next) < 1e12f)) { next = head + rest; s.cur = next; }
        s.prev = s.cur; s.cur = next;
        s.skin.m = rotBetween(rest, next - head) * P.m; s.skin.t = head - s.skin.m * j.head;
    } }
    if (!todo.empty()) last = h;
    for (int i : todo) { st[i].done = true; const Xf& b = good[rig.joints[i].bone]; M3 inv = b.m.inverse(); local[i] = {inv * st[i].skin.m, inv * (st[i].skin.t - b.t)}; }
    for (int i : todo) { int b = rig.joints[i].bone; from[b] = good[b]; fromSeen[b] = 1; }
}
