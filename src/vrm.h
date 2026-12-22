// VRM 0.x / 1.0 avatar loading (binary glTF).
#pragma once
#include "base.h"
#include <memory>
enum Bone { B_Hips, B_Spine, B_Chest, B_Neck, B_Head,
    B_LShoulder, B_LUpArm, B_LLoArm, B_LHand, B_LThigh, B_LShin, B_LFoot, B_LToes,
    B_LThumb1, B_LThumb2, B_LThumb3, B_LIndex1, B_LIndex2, B_LIndex3, B_LMiddle1, B_LMiddle2, B_LMiddle3,
    B_LRing1, B_LRing2, B_LRing3, B_LLittle1, B_LLittle2, B_LLittle3,
    B_RShoulder, B_Count = B_RShoulder + 23 };
constexpr int SIDE = B_RShoulder - B_LShoulder;       // left bone + SIDE = right bone
int boneParent(int b);
struct Image { int w = 0, h = 0; std::vector<u8> px; };
struct AMat { std::string name; int image = -1; float col[4] = {1, 1, 1, 1}; int mode = 0; float cutoff = .5f; bool twoSided = false; int queue = 0; };  // mode 0 opaque,1 mask,2 blend
struct AVert { V3 p, n; float u, v; u16 b[4]; float w[4]; };   // b: body bone, or B_Count + index of a swinging joint
struct ACollider { int bone; V3 a, b; float radius; bool inside; };
struct AJoint { V3 head, tail; int parent /* as AVert::b */, bone /* body bone it hangs from */; float stiffness, drag, gravity, radius; V3 down; std::vector<int> colliders; };
struct ATri { u32 i[3]; int mat; };
struct Avatar {
    std::vector<AVert> verts; std::vector<ATri> tris; std::vector<AMat> mats; std::vector<Image> images;
    bool has[B_Count] = {}; V3 joint[B_Count];
    std::vector<AJoint> swing; std::vector<ACollider> colliders;      // hair and cloth; parents come before children
    int body(int b) const { return b < B_Count ? b : swing[b - B_Count].bone; }
    float sole = 0, headTop = 0;                      // vertical extent without hair
};
Avatar loadVrm(const Bytes& file);
