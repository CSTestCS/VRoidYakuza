// Hair and cloth simulation (VRM spring bones), independent of the graphics API.
//
// Every swinging joint has its own slot in a model part's bone list. In the converted file that slot names the
// body bone the joint hangs from, so without this code the hair is simply rigid. While the game draws, the bone
// matrices of those slots are multiplied by `local`, the joint's simulated motion relative to that body bone.
#pragma once
#include "base.h"
#include <memory>
// A body bone: joint position in the avatar and in the original character, both in the model's rest pose.
struct RigBone { V3 avatar, original; int parent; u32 loose; u32 kind; };   // loose: not attached to `parent` in the game's skeleton; kind: 1 limb (used to tell the skeletons apart), 2 foot
struct RigCollider { int bone; V3 a, b; float radius; u32 inside; };
struct RigJoint { V3 head, tail; int parent, bone; float stiffness, drag, radius; V3 gravity; std::vector<int> colliders; };   // parent: joint or -1; bone: index into Rig::bones
constexpr int JOINT = 0x10000;                             // slots >= JOINT are simulated joints
struct RigBatch { u32 count[3]; std::vector<int> slot; std::vector<int> same; int mark[6] = {-1, -1, -1, -1, -1, -1}; };  // index counts for list, strip and restart-strip drawing; same: first slot with an identical matrix (filled by load)
struct Rig {
    std::vector<RigBone> bones; int marks[6] = {}; int root = 0; V3 rootPos; std::vector<RigJoint> joints; std::vector<RigCollider> colliders; std::vector<RigBatch> batches;
    void save(Bytes& out) const;
    static Rig load(const Bytes& in, size_t& at);
};
struct Palette { size_t at = 0; int layout = -1; };        // at: float index
// Finds this part's bone matrices inside shader constants, whatever their storage order. `from` allows repeated search.
bool findPalette(const float* f, size_t n, const RigBatch& b, size_t from, Palette& out);
bool isPalette(const float* f, size_t n, const RigBatch& b, const Palette& at);
Xf readMatrix(const float* f, int layout); void writeMatrix(float* f, int layout, const Xf& m); size_t matrixStride(int layout);

struct PhysicsOptions { float movement = .3f, strength = 1; bool swing = true, proportions = true; };
// Per frame: begin(), then capture() bones, then advance(). More bones may be captured and advance() called again in the same frame.
class Sim {
    struct State { V3 cur, prev, head; bool live = false, done = false; Xf skin; };
    std::vector<State> st; std::vector<Xf> pose, good; std::vector<char> seen; bool rootSeen = false, rootDone = false, haveTurn = false, relative = false; Xf rootPrev, turn; V3 drift, shift; float last = 0, foreign = 0; double idle = 0; int votes = 0;
    void solve();
public:
    Rig rig; PhysicsOptions opt; std::vector<Xf> local, fix; bool any = false; u64 steps = 0; int skeleton = -1;   // skeleton in use: 0 the avatar's, 1 the original one
    explicit Sim(Rig r);
    void begin();
    void capture(int bone, const Xf& m) { if (!seen[bone]) { seen[bone] = 1; pose[bone] = m; any = true; } }   // first pass of each frame counts
    void advance(float dt);
    Xf apply(int slot, const Xf& m) const { return slot < JOINT ? m * fix[slot] : m * fix[rig.joints[slot - JOINT].bone] * local[slot - JOINT]; }   // m: the matrix the game wrote for this slot
};
