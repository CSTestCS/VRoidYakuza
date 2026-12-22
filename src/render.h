// Applies the hair and cloth simulation while the game draws (Direct3D 11).
#pragma once
#include "physics.h"
void installRenderHooks(const PhysicsOptions& opt);        // call once, before the game creates its graphics device
void addRigs(const Bytes& physics);                        // makes the parts of one converted model known
void setRenderOptions(const PhysicsOptions& opt);
void removeRenderHooks();                                  // turns the feature off again (hooks stay, but do nothing)
