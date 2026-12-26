// Hair and cloth simulation (VRM spring bones), independent of the graphics API.
//
// Every swinging joint has its own slot in a model part's bone list. In the converted file that slot names the
// body bone the joint hangs from, so without this code the hair is simply rigid. While the game draws, the bone
// matrices of those slots are multiplied by `local`, the joint's simulated motion relative to that body bone.
#pragma once
#include "base.h"
#include <memory>
// A body bone: joint position in the avatar and in the original character, both in the model's rest pose.
struct RigBone { V3 avatar, original; int parent; u32 loose; u32 kind; };   // loose: not attached to `parent` in the game's skeleton; kind: 1 limb (used to tell the skeletons apart), 2 foot, 3 upper arm
struct RigCollider { int bone; V3 a, b; float radius; u32 inside; };
struct RigJoint { V3 head, tail; int parent, bone; float stiffness, drag, radius; V3 gravity; std::vector<int> colliders; };   // parent: joint or -1; bone: index into Rig::bones
constexpr int JOINT = 0x10000;                             // slots >= JOINT are simulated joints
struct RigBatch { u32 count[3]; std::vector<int> slot; std::vector<int> same; int mark[6] = {-1, -1, -1, -1, -1, -1}; };  // index counts for list, strip and restart-strip drawing; same: first slot with an identical matrix (filled by load)
constexpr u32 TAGS = 128;                                  // how many models can be told apart by the size of their parts
struct Rig {
    u32 tag = 0;                                           // only used while converting
    std::vector<RigBone> bones; int marks[6] = {}; int root = 0; V3 rootPos; std::vector<RigJoint> joints; std::vector<RigCollider> colliders; std::vector<RigBatch> batches;
    void save(Bytes& out) const;
    static Rig load(const Bytes& in, size_t& at);
};
struct Palette { size_t at = 0; int layout = -1; };        // at: float index
// Finds this part's bone matrices inside shader constants, whatever their storage order. `from` allows repeated search.
bool findPalette(const float* f, size_t n, const RigBatch& b, size_t from, Palette& out);
bool isPalette(const float* f, size_t n, const RigBatch& b, const Palette& at);
// For lists at the place in a buffer where they are known to begin: only the part's own pattern counts, whatever shape the bones are in. The game may
// stretch or flatten single bones, in cutscenes for instance, and the part still has to be corrected. `odd`: such a slot, or -1.
bool isNamed(const float* f, size_t n, const RigBatch& b, int layout, int& odd);
Xf readMatrix(const float* f, int layout); void writeMatrix(float* f, int layout, const Xf& m); size_t matrixStride(int layout);

struct PhysicsOptions { float movement = .3f, strength = 1; bool swing = true, proportions = true; };
// Per frame: begin(), then capture() bones, then advance(). More bones may be captured and advance() called again in the same frame.
// Several poses may be around at once (the next frame, a mirror...). use() switches between them, settle() corrects one without moving time on.
class Sim {
    struct State { V3 cur, prev, head; bool live = false, done = false; Xf skin; };
    struct Pose { u64 key; std::vector<Xf> pose; std::vector<char> seen; }; std::vector<Pose> others; u64 current = 0;
    std::vector<State> st; std::vector<Xf> pose, good, from; std::vector<char> fromSeen; std::vector<char> seen; bool rootSeen = false, rootDone = false, haveTurn = false, relative = false; Xf rootPrev, turn; V3 drift, shift; float last = 0, foreign = 0, pace = 0, step = 0; double idle = 0; int votes = 0; bool ownRest = false; std::vector<Xf> whole; V3 armAt;
public:
    Rig rig; PhysicsOptions opt; std::vector<Xf> local, fix; std::vector<char> shape; bool any = false; u64 steps = 0; int skeleton = -1;   // skeleton in use: 0 the avatar's, 1 the original one, 2 the original one with its own rest pose
    struct Past { u64 key; std::vector<Xf> local; }; std::vector<Past> past;      // how hair and cloth hung in the latest poses: a pose drawn several times looks the same every time
    const Past* known(u64 key) const { for (auto& p : past) if (p.key == key) return &p; return nullptr; }
    void remember(u64 key) { for (auto& p : past) if (p.key == key) { p.local = local; return; } if (past.size() > 11) past.erase(past.begin()); past.push_back({key, local}); }
    float usual() const { return pace; } void away(double t) { idle = t; }      // usual time from one pose to the next; time without any
    long long stepAt = 0, seenAt = 0; u32 stepFrame = 0;
    u64 stepKey = 0; float shoulders[3] = {}, scales[2] = {};      // for the log: shoulder width as the game placed it, as corrected, as in the avatar; smallest and largest bone scale
    explicit Sim(Rig r);
    void begin(); void use(u64 key); bool complete() const; void settle();
    void capture(int bone, const Xf& m) { if (!seen[bone]) { seen[bone] = 1; pose[bone] = m; any = true; } }   // first pass of each frame counts
    int bodyOf(int slot) const { return slot < JOINT ? slot : rig.joints[slot - JOINT].bone; }      // a swinging joint's slot holds the matrix of the body bone it hangs from
    void advance(float dt);
    // shape: 0 an ordinary bone; 1 stretched by the game, which it stays, only its place changes; 2 flattened, so that nothing can be told from the matrix itself
    Xf apply(int slot, const Xf& m) const {
        int b = bodyOf(slot); if (slot >= JOINT) return (shape[b] ? good[b] : m * fix[b]) * local[slot - JOINT];
        return shape[b] ? Xf{m.m, good[b] * rig.bones[b].avatar - m.m * rig.bones[b].avatar} : m * fix[b]; }   // m: the matrix the game wrote for this slot
};
