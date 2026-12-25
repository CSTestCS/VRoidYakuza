// Turns an avatar into game model data, using the player's own game files as the template.
#pragma once
#include "par.h"
#include "vrm.h"
#include "physics.h"
struct Options { int texSize = 4096; float heightAdjust = 1; };
struct Atlas { Bytes opaque, alpha; /* DDS files */ };
struct OutTri { u32 v[3]; };                               // indices into OutMesh::verts
struct OutVert { u32 src; float u, v; bool flip; };
struct OutMesh { std::vector<OutVert> verts; std::vector<OutTri> opaque, alpha; };
struct Prepared { Avatar av; OutMesh mesh; Atlas atlas; float targetHeight = 1.84f; Options opt; };
Prepared prepareAvatar(const Bytes& vrm, const Options& opt);
bool isGmd(const Bytes& b);
float gmdHeight(const Bytes& gmd);                         // 0 if it cannot be measured
Bytes convertSkeleton(const Bytes& gmd, const Prepared& P, const std::string& newName);
// All archives of one character folder, converted together. Returns indices of changed archives.
// Appends the description of the swinging parts to `physics`.
std::vector<int> convertCharacter(std::vector<Par*>& pars, const Prepared& P, Bytes& physics);
