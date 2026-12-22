// Hair and cloth simulation (VRM spring bones), independent of the graphics API.
//
// Every swinging joint has its own slot in a model part's bone list. In the converted file that slot names the
// body bone the joint hangs from, so without this code the hair is simply rigid. While the game draws, the bone
// matrices of those slots are multiplied by `local`, the joint's simulated motion relative to that body bone.
#pragma once
#include "base.h"
#include <memory>
struct RigCollider { int bone; V3 a, b; float radius; u32 inside; };
struct RigJoint { V3 head, tail; int parent, bone; float stiffness, drag, radius; V3 gravity; std::vector<int> colliders; };   // parent: joint or -1; bone: index into Rig::bones
constexpr int JOINT = 0x10000;                             // slots >= JOINT are simulated joints
struct RigBatch { u32 count[3]; std::vector<int> slot; std::vector<int> same; };  // index counts for list, strip and restart-strip drawing; same: first slot with an identical matrix (filled by load)
struct Rig {
    u32 bones = 0; int root = 0; V3 rootPos; std::vector<RigJoint> joints; std::vector<RigCollider> colliders; std::vector<RigBatch> batches;
    void save(Bytes& out) const;
    static Rig load(const Bytes& in, size_t& at);
};
struct Palette { size_t at = 0; int layout = -1; };        // at: float index
// Finds this part's bone matrices inside shader constants, whatever their storage order. `from` allows repeated search.
bool findPalette(const float* f, size_t n, const RigBatch& b, size_t from, Palette& out);
Xf readMatrix(const float* f, int layout); void writeMatrix(float* f, int layout, const Xf& m); size_t matrixStride(int layout);

struct PhysicsOptions { float movement = .3f, strength = 1; };
class Sim {
    struct State { V3 cur, prev, head; bool live = false; };
    std::vector<State> st; std::vector<Xf> pose; std::vector<char> seen; bool rootSeen = false; Xf rootPrev; V3 drift; float last = 0; double idle = 0;
public:
    Rig rig; PhysicsOptions opt; std::vector<Xf> local; bool any = false; u64 steps = 0;
    explicit Sim(Rig r);
    void capture(int bone, const Xf& m) { if (!seen[bone]) { seen[bone] = 1; pose[bone] = m; any = true; } }   // first pass of each frame counts
    void step(float dt);
};
