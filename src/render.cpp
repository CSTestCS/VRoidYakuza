// The game uploads bone matrices as shader constants before drawing each part. This file keeps a copy of what the
// game writes into its constant buffers, recognises the avatar's parts by their size when they are drawn, and draws
// them with a private copy of the constants in which the hair and cloth slots carry the simulated motion.
// The game's own buffers and all other draw calls stay exactly as they are.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define INITGUID
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include "../third_party/minhook/include/MinHook.h"
#include "render.h"

static PhysicsOptions options; static std::atomic<bool> enabled{false};
static std::mutex rigMx; static std::vector<std::unique_ptr<Sim>> sims; static std::vector<u64> known;
static std::atomic<u8> wanted[8192];                       // quick filter on index counts
static std::atomic<LONGLONG> lastStep{0}, lastPresent{0}; static std::atomic<bool> dirty{false};
static LONGLONG ticks() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static double seconds(LONGLONG d) { static double f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return 1.0 / q.QuadPart; }(); return d * f; }

void addRigs(const Bytes& b) {
    if (!enabled) return; u64 h = fnv(b.data(), b.size()); std::lock_guard<std::mutex> l(rigMx); if (std::find(known.begin(), known.end(), h) != known.end()) return; known.push_back(h);
    for (size_t at = 0; at < b.size();) { auto s = std::make_unique<Sim>(Rig::load(b, at)); s->opt = options; for (auto& q : s->rig.batches) for (u32 c : q.count) wanted[c & 8191] = 1; sims.push_back(std::move(s)); }
}
static void stepAll(LONGLONG now) {
    std::lock_guard<std::mutex> l(rigMx); float dt = lastStep ? (float)seconds(now - lastStep) : 1 / 60.f; if (dt < .0005f) return; lastStep = now; dirty = false; for (auto& s : sims) s->step(dt);
}

// ---- Copies of the game's constant buffers -------------------------------------------------------------------
struct alignas(64) Line { float f[16] = {}; };             // games write constants with aligned vector instructions
struct Shadow { std::vector<Line> lines; size_t bytes = 0; float* data() { return lines[0].f; } void* real = nullptr; bool filled = false; };
static std::mutex shMx; static std::unordered_map<u64, std::shared_ptr<Shadow>> shadows; static std::unordered_map<void*, void*> lastCtx;
static u64 keyOf(void* c, void* b) { return (u64)(size_t)b * 31 ^ (u64)(size_t)c << 1; }
static UINT constantSize(ID3D11Resource* r) { D3D11_RESOURCE_DIMENSION d; r->GetType(&d); if (d != D3D11_RESOURCE_DIMENSION_BUFFER) return 0; D3D11_BUFFER_DESC q; ((ID3D11Buffer*)r)->GetDesc(&q); return (q.BindFlags & D3D11_BIND_CONSTANT_BUFFER) && q.ByteWidth >= 96 ? q.ByteWidth : 0; }
static std::shared_ptr<Shadow> shadowOf(void* c, void* b, UINT size) {      // size 0: look up only
    std::lock_guard<std::mutex> l(shMx); auto k = keyOf(c, b);
    if (!size) { auto i = shadows.find(k); if (i == shadows.end()) { auto o = lastCtx.find(b); if (o != lastCtx.end()) i = shadows.find(keyOf(o->second, b)); } return i == shadows.end() ? nullptr : i->second; }
    if (shadows.size() > 20000) { for (auto i = shadows.begin(); i != shadows.end();) i = i->second->real ? std::next(i) : shadows.erase(i); lastCtx.clear(); }
    auto& s = shadows[k]; if (!s || s->bytes != size) { s = std::make_shared<Shadow>(); s->bytes = size; s->lines.resize((size + 63) / 64); } lastCtx[b] = c; return s;
}

// ---- Hook plumbing: immediate and deferred contexts may use different functions, so each hook has several slots ----
constexpr int SLOTS = 4;
template <class F> struct Hook { void* at[SLOTS] = {}; F* orig[SLOTS] = {}; };
static std::mutex hookMx; static thread_local int inside = 0; struct Inside { Inside() { inside++; } ~Inside() { inside--; } };
static Hook<HRESULT STDMETHODCALLTYPE(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*)> kMap;
static Hook<void STDMETHODCALLTYPE(ID3D11DeviceContext*, ID3D11Resource*, UINT)> kUnmap;
static Hook<void STDMETHODCALLTYPE(ID3D11DeviceContext*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT)> kUpdate;
static Hook<void STDMETHODCALLTYPE(ID3D11DeviceContext1*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT, UINT)> kUpdate1;
static Hook<void STDMETHODCALLTYPE(ID3D11DeviceContext*, UINT, UINT, INT)> kDraw;
static Hook<void STDMETHODCALLTYPE(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT)> kDrawInst;
static Hook<HRESULT STDMETHODCALLTYPE(IDXGISwapChain*, UINT, UINT)> kPresent;
static Hook<HRESULT STDMETHODCALLTYPE(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*)> kPresent1;
static Hook<HRESULT STDMETHODCALLTYPE(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**)> kSwap;
static Hook<HRESULT STDMETHODCALLTYPE(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**)> kSwapHwnd;
static Hook<HRESULT STDMETHODCALLTYPE(ID3D11Device*, UINT, ID3D11DeviceContext**)> kDeferred;
template <class F, class D> static void attach(Hook<F>& h, void* object, int index, D detours) {
    void* f = (*(void***)object)[index]; for (int i = 0; i < SLOTS; i++) { if (h.at[i] == f) return; if (h.at[i]) continue; h.at[i] = f; MH_STATUS r = MH_CreateHook(f, detours[i], (void**)&h.orig[i]); if (r == MH_OK) r = MH_EnableHook(f); if (r != MH_OK) logf("physics: could not hook graphics function %d (%s)", index, MH_StatusToString(r)); return; }
}
#define DETOURS(name) std::array<void*, SLOTS>{(void*)name<0>, (void*)name<1>, (void*)name<2>, (void*)name<3>}

template <int I> static HRESULT STDMETHODCALLTYPE dMap(ID3D11DeviceContext* c, ID3D11Resource* r, UINT s, D3D11_MAP t, UINT f, D3D11_MAPPED_SUBRESOURCE* m) {
    HRESULT h = kMap.orig[I](c, r, s, t, f, m); if (FAILED(h) || inside || !enabled || !m || !r || (t != D3D11_MAP_WRITE_DISCARD && t != D3D11_MAP_WRITE_NO_OVERWRITE)) return h;
    try { if (UINT n = constantSize(r)) { auto q = shadowOf(c, r, n); if (t == D3D11_MAP_WRITE_DISCARD) q->filled = true; if (q->filled && m->pData) { q->real = m->pData; m->pData = q->data(); } } } catch (...) {}
    return h;
}
template <int I> static void STDMETHODCALLTYPE dUnmap(ID3D11DeviceContext* c, ID3D11Resource* r, UINT s) {
    if (!inside && r) try { D3D11_RESOURCE_DIMENSION d; r->GetType(&d); if (d == D3D11_RESOURCE_DIMENSION_BUFFER) { std::shared_ptr<Shadow> q; { std::lock_guard<std::mutex> l(shMx); auto i = shadows.find(keyOf(c, r)); if (i != shadows.end()) q = i->second; } if (q && q->real) { D3D11_BUFFER_DESC b; ((ID3D11Buffer*)r)->GetDesc(&b); memcpy(q->real, q->data(), std::min<size_t>(b.ByteWidth, q->bytes)); q->real = nullptr; } } } catch (...) {}
    kUnmap.orig[I](c, r, s);
}
static void updated(ID3D11DeviceContext* c, ID3D11Resource* r, const D3D11_BOX* b, const void* p) {
    if (inside || !enabled || !r || !p) return; try { if (UINT n = constantSize(r)) { auto q = shadowOf(c, r, n); UINT a = b ? b->left : 0, e = b ? std::min(b->right, n) : n; if (a < e) memcpy((u8*)q->data() + a, p, e - a); q->filled = true; } } catch (...) {}
}
template <int I> static void STDMETHODCALLTYPE dUpdate(ID3D11DeviceContext* c, ID3D11Resource* r, UINT s, const D3D11_BOX* b, const void* p, UINT x, UINT y) { updated(c, r, b, p); Inside g; kUpdate.orig[I](c, r, s, b, p, x, y); }
template <int I> static void STDMETHODCALLTYPE dUpdate1(ID3D11DeviceContext1* c, ID3D11Resource* r, UINT s, const D3D11_BOX* b, const void* p, UINT x, UINT y, UINT f) { updated(c, r, b, p); Inside g; kUpdate1.orig[I](c, r, s, b, p, x, y, f); }

// ---- Drawing the avatar's parts --------------------------------------------------------------------------------
struct Bound { ID3D11Buffer* b[14] = {}; ID3D11DeviceContext1* c1 = nullptr; UINT first[14] = {}, count[14] = {}; ~Bound() { for (auto x : b) if (x) x->Release(); if (c1) c1->Release(); } };
static std::mutex poolMx; static std::unordered_map<u64, ID3D11Buffer*> pool;
static ID3D11Buffer* scratch(ID3D11DeviceContext* c, UINT size) {      // one private buffer per context and size
    std::lock_guard<std::mutex> l(poolMx); auto& b = pool[(u64)(size_t)c * 131 + size]; if (!b) { ID3D11Device* d; c->GetDevice(&d); D3D11_BUFFER_DESC q{size, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0}; if (FAILED(d->CreateBuffer(&q, nullptr, &b))) b = nullptr; d->Release(); } return b;
}
static std::atomic<int> matched{0}, missed{0};
template <class Call> static void drawPart(ID3D11DeviceContext* c, UINT n, Call&& call) {
    if (inside || !enabled || !wanted[n & 8191]) return call();
    Inside g; Bound B; std::vector<std::pair<int, std::vector<float>>> changed; bool ours = false, hit = false; UINT biggest = 0; int layout = 0;
    try {
        if (dirty && lastPresent == 0 && seconds(ticks() - lastStep) > .012) stepAll(ticks());     // only if frames cannot be observed directly
        std::unique_lock<std::mutex> l(rigMx);
        for (auto& s : sims) for (auto& q : s->rig.batches) if (n == q.count[0] || n == q.count[1] || n == q.count[2]) {
            if (!ours) { ours = true; c->VSGetConstantBuffers(0, 14, B.b); if (SUCCEEDED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&B.c1)) && B.c1) { ID3D11Buffer* t[14] = {}; B.c1->VSGetConstantBuffers1(0, 14, t, B.first, B.count); for (auto x : t) if (x) x->Release(); } }
            if (hit) break; bool captured = false, swings = false; for (int x : q.slot) swings |= x >= JOINT;
            for (int i = 0; i < 14; i++) if (B.b[i]) {
                auto sh = shadowOf(c, B.b[i], 0); if (!sh || !sh->filled) continue; size_t a = B.first[i] * 4ull, e = sh->bytes / 4; if (B.count[i]) e = std::min(e, a + B.count[i] * 4ull); if (a >= e) continue; biggest = std::max(biggest, (UINT)(e - a) * 4);
                const float* f = sh->data() + a; size_t len = e - a; Palette p; std::vector<float> copy;
                for (size_t from = 0; findPalette(f, len, q, from, p);) {
                    size_t st = matrixStride(p.layout); from = p.at + st * q.slot.size();
                    if (!captured) { bool real = false; for (size_t k = 0; k < q.slot.size(); k++) { Xf m = readMatrix(f + p.at + st * k, p.layout); real |= std::fabs(m.t.x) + std::fabs(m.t.y) + std::fabs(m.t.z) > 1e-6f || std::fabs(m.m.c[0].x - 1) > 1e-6f; if (dot(m.m.c[0], cross(m.m.c[1], m.m.c[2])) < 0) { real = false; break; } }     // skip placeholders and mirror images
                        if (real) { captured = true; for (size_t k = 0; k < q.slot.size(); k++) if (q.slot[k] < JOINT) s->capture(q.slot[k], readMatrix(f + p.at + st * k, p.layout)); } }
                    hit = true; layout = p.layout; if (!swings) break; if (copy.empty()) copy.assign(f, f + len);
                    for (size_t k = 0; k < q.slot.size(); k++) if (q.slot[k] >= JOINT) { float* o = copy.data() + p.at + st * k; writeMatrix(o, p.layout, readMatrix(o, p.layout) * s->local[q.slot[k] - JOINT]); }
                }
                if (!copy.empty()) changed.emplace_back(i, std::move(copy));
            }
            if (hit) { dirty = true; if (!matched++) { static const char* n[] = {"3 rows", "4 rows", "4 columns"}; logf("physics: running (bone matrices found: %s)", n[layout]); } }
        }
        l.unlock();
        if (ours && !hit && missed++ == 600 && !matched) logf("physics: the avatar's bone data was not found in the shader constants (largest buffer %u bytes), so hair and clothes stay rigid", biggest);
        for (auto& x : changed) { UINT size = (UINT)(x.second.size() * 4 + 15) & ~15u; ID3D11Buffer* b = scratch(c, size); D3D11_MAPPED_SUBRESOURCE m; if (!b || FAILED(c->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { x.first = -1; continue; } memcpy(m.pData, x.second.data(), x.second.size() * 4); c->Unmap(b, 0); c->VSSetConstantBuffers(x.first, 1, &b); }
    } catch (...) {}
    call();
    for (auto& x : changed) if (x.first >= 0) { int i = x.first; if (B.c1 && B.first[i]) B.c1->VSSetConstantBuffers1(i, 1, &B.b[i], &B.first[i], &B.count[i]); else c->VSSetConstantBuffers(i, 1, &B.b[i]); }
}
template <int I> static void STDMETHODCALLTYPE dDraw(ID3D11DeviceContext* c, UINT n, UINT s, INT b) { drawPart(c, n, [&] { kDraw.orig[I](c, n, s, b); }); }
template <int I> static void STDMETHODCALLTYPE dDrawInst(ID3D11DeviceContext* c, UINT n, UINT k, UINT s, INT b, UINT i) { drawPart(c, n, [&] { kDrawInst.orig[I](c, n, k, s, b, i); }); }

// ---- Frames and device creation ----------------------------------------------------------------------------------
static void frame(UINT flags) { if (inside || !enabled || (flags & DXGI_PRESENT_TEST)) return; try { LONGLONG t = ticks(); lastPresent = t; stepAll(t); } catch (...) {} }
template <int I> static HRESULT STDMETHODCALLTYPE dPresent(IDXGISwapChain* s, UINT a, UINT f) { frame(f); Inside g; return kPresent.orig[I](s, a, f); }
template <int I> static HRESULT STDMETHODCALLTYPE dPresent1(IDXGISwapChain1* s, UINT a, UINT f, const DXGI_PRESENT_PARAMETERS* p) { frame(f); Inside g; return kPresent1.orig[I](s, a, f, p); }
template <class T> static T* as(IUnknown* u) { T* t = nullptr; return u && SUCCEEDED(u->QueryInterface(__uuidof(T), (void**)&t)) ? t : nullptr; }
static void hookSwap(IUnknown* u) { std::lock_guard<std::mutex> l(hookMx); if (auto s = as<IDXGISwapChain>(u)) { attach(kPresent, s, 8, DETOURS(dPresent)); s->Release(); } if (auto s = as<IDXGISwapChain1>(u)) { attach(kPresent1, s, 22, DETOURS(dPresent1)); s->Release(); } }
template <int I> static HRESULT STDMETHODCALLTYPE dSwap(IDXGIFactory* f, IUnknown* d, DXGI_SWAP_CHAIN_DESC* q, IDXGISwapChain** o) { HRESULT h = kSwap.orig[I](f, d, q, o); if (SUCCEEDED(h) && o) hookSwap(*o); return h; }
template <int I> static HRESULT STDMETHODCALLTYPE dSwapHwnd(IDXGIFactory2* f, IUnknown* d, HWND w, const DXGI_SWAP_CHAIN_DESC1* q, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* x, IDXGIOutput* p, IDXGISwapChain1** o) { HRESULT h = kSwapHwnd.orig[I](f, d, w, q, x, p, o); if (SUCCEEDED(h) && o) hookSwap(*o); return h; }
static void hookContext(ID3D11DeviceContext* c) {
    std::lock_guard<std::mutex> l(hookMx); attach(kDraw, c, 12, DETOURS(dDraw)); attach(kMap, c, 14, DETOURS(dMap)); attach(kUnmap, c, 15, DETOURS(dUnmap)); attach(kDrawInst, c, 20, DETOURS(dDrawInst)); attach(kUpdate, c, 48, DETOURS(dUpdate));
    if (auto c1 = as<ID3D11DeviceContext1>(c)) { attach(kUpdate1, c1, 116, DETOURS(dUpdate1)); c1->Release(); }
}
template <int I> static HRESULT STDMETHODCALLTYPE dDeferred(ID3D11Device* d, UINT f, ID3D11DeviceContext** o) { HRESULT h = kDeferred.orig[I](d, f, o); if (SUCCEEDED(h) && o && *o) hookContext(*o); return h; }
static void hookDevice(ID3D11Device* d) {
    static std::atomic<bool> told{false}; if (!told.exchange(true)) logf("physics: connected to the game's graphics");
    ID3D11DeviceContext* c = nullptr; d->GetImmediateContext(&c); if (c) { hookContext(c); c->Release(); }
    { std::lock_guard<std::mutex> l(hookMx); attach(kDeferred, d, 27, DETOURS(dDeferred)); }
    if (auto x = as<IDXGIDevice>(d)) { IDXGIAdapter* a = nullptr; if (SUCCEEDED(x->GetAdapter(&a))) { IDXGIFactory* f = nullptr; if (SUCCEEDED(a->GetParent(__uuidof(IDXGIFactory), (void**)&f))) { std::lock_guard<std::mutex> l(hookMx); attach(kSwap, f, 10, DETOURS(dSwap)); if (auto f2 = as<IDXGIFactory2>(f)) { attach(kSwapHwnd, f2, 15, DETOURS(dSwapHwnd)); f2->Release(); } f->Release(); } a->Release(); } x->Release(); }
}
static decltype(&D3D11CreateDevice) oCreate; static decltype(&D3D11CreateDeviceAndSwapChain) oCreateSwap;
static HRESULT WINAPI hCreate(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE m, UINT f, const D3D_FEATURE_LEVEL* l, UINT n, UINT v, ID3D11Device** d, D3D_FEATURE_LEVEL* g, ID3D11DeviceContext** c) { HRESULT h = oCreate(a, t, m, f, l, n, v, d, g, c); if (SUCCEEDED(h)) { if (d && *d) hookDevice(*d); else if (c && *c) { ID3D11Device* x; (*c)->GetDevice(&x); hookDevice(x); x->Release(); } } return h; }
static HRESULT WINAPI hCreateSwap(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE m, UINT f, const D3D_FEATURE_LEVEL* l, UINT n, UINT v, const DXGI_SWAP_CHAIN_DESC* q, IDXGISwapChain** s, ID3D11Device** d, D3D_FEATURE_LEVEL* g, ID3D11DeviceContext** c) { HRESULT h = oCreateSwap(a, t, m, f, l, n, v, q, s, d, g, c); if (SUCCEEDED(h)) { if (d && *d) hookDevice(*d); if (s && *s) hookSwap(*s); } return h; }
void installRenderHooks(const PhysicsOptions& o) {
    // Importing the function makes sure d3d11.dll is loaded by now; the hook itself needs the address inside that DLL.
    static void* volatile keep = (void*)&D3D11CreateDevice; (void)keep; options = o; HMODULE m = GetModuleHandleW(L"d3d11"); if (!m) return;
    auto a = MH_CreateHook((void*)GetProcAddress(m, "D3D11CreateDevice"), (void*)hCreate, (void**)&oCreate), b = MH_CreateHook((void*)GetProcAddress(m, "D3D11CreateDeviceAndSwapChain"), (void*)hCreateSwap, (void**)&oCreateSwap); enabled = a == MH_OK || b == MH_OK;
}
void setRenderOptions(const PhysicsOptions& o) { std::lock_guard<std::mutex> l(rigMx); options = o; for (auto& s : sims) s->opt = o; }
void removeRenderHooks() { enabled = false; }
