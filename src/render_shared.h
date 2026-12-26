// Shared by the Direct3D 11 and 12 parts.
#pragma once
#include <array>
#include <atomic>
#include <mutex>
#include "../third_party/minhook/include/MinHook.h"
#include "render.h"
extern PhysicsOptions options; extern std::atomic<bool> enabled, direct12; extern std::mutex rigMx, hookMx; extern std::vector<std::unique_ptr<Sim>> sims;
extern std::atomic<u8> wanted[8192];                       // quick filter on index counts
extern std::atomic<u32> frames;                            // frames shown so far
extern thread_local int inside; struct Inside { Inside() { inside++; } ~Inside() { inside--; } };
LONGLONG ticks(); double seconds(LONGLONG d); void sayRunning(const char* api, int layout); void saySkeleton(Sim& s); void hookFactory(IUnknown* factory); void saveDiagnostic(const Bytes& b); void install12();

// Different objects of one interface may use different functions, so each hook has several slots.
constexpr int SLOTS = 24;
template <class F> struct Hook { void* at[SLOTS] = {}; F* orig[SLOTS] = {}; };
template <class F, class D> void attach(Hook<F>& h, void* object, int index, D detours) {      // call with hookMx held
    void* f = (*(void***)object)[index]; for (int i = 0; i < SLOTS; i++) { if (h.at[i] == f) return; if (h.at[i]) continue; h.at[i] = f; MH_STATUS r = MH_CreateHook(f, detours[i], (void**)&h.orig[i]); if (r == MH_OK) r = MH_EnableHook(f); if (r != MH_OK) logf("physics: could not hook graphics function %d (%s)", index, MH_StatusToString(r)); return; }
    static int told = 0; if (told++ < 5) logf("physics: too many kinds of graphics function %d", index);
}
#define DETOURS(name) std::array<void*, SLOTS>{(void*)name<0>, (void*)name<1>, (void*)name<2>, (void*)name<3>, (void*)name<4>, (void*)name<5>, (void*)name<6>, (void*)name<7>, (void*)name<8>, (void*)name<9>, (void*)name<10>, (void*)name<11>, (void*)name<12>, (void*)name<13>, (void*)name<14>, (void*)name<15>, (void*)name<16>, (void*)name<17>, (void*)name<18>, (void*)name<19>, (void*)name<20>, (void*)name<21>, (void*)name<22>, (void*)name<23>}
