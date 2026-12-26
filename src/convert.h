// Turns an avatar into game model data, using the player's own game files as the template.
#pragma once
#include "par.h"
#include "vrm.h"
#include "physics.h"
#include <functional>
#include <set>
struct Options { int texSize = 4096; float heightAdjust = 1; };
struct Atlas { Bytes opaque, alpha; /* DDS files */ };
struct OutTri { u32 v[3]; int mat; };                               // indices into OutMesh::verts
struct OutVert { u32 src; float u, v; bool flip; };
struct OutMesh { std::vector<OutVert> verts; std::vector<OutTri> opaque, alpha; };
struct Prepared { Avatar av; OutMesh mesh; Atlas atlas; float targetHeight = 1.84f; Options opt; std::set<int> top; /* materials to leave out when the character has thrown off the top */ mutable u32 models = 0; size_t listMax = 32; /* most bones in one list */ };
// `early` sees the avatar while its textures are still in memory.
Prepared prepareAvatar(const Bytes& vrm, const Options& opt, const std::function<void(Prepared&)>& early = {});
// One entry per texture (or plain colour) of the avatar: the picture shows where it is worn, front and back, next to the texture itself.
struct Garment { std::string name; std::vector<int> mats; Bytes png; };
std::vector<Garment> listGarments(const Avatar& A, bool pictures);
bool isGmd(const Bytes& b);
float gmdHeight(const Bytes& gmd);                         // 0 if it cannot be measured
Bytes convertSkeleton(const Bytes& gmd, const Prepared& P, const std::string& newName);
// All archives of one character folder, converted together. Returns indices of changed archives.
// Appends the description of the swinging parts to `physics`.
// bare: this is one of the character's outfits without a top.
std::vector<int> convertCharacter(std::vector<Par*>& pars, const Prepared& P, Bytes& physics, bool bare = false);
