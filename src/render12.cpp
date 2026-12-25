// Direct3D 12 (the 2025 release). The game writes bone matrices into upload memory, records draw calls that point at
// them, and submits the recorded lists. This file notes which memory the avatar's draw calls point at, and just before
// submission replaces the matrices there with the corrected and simulated ones. Everything else stays untouched.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define INITGUID
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <algorithm>
#include <emmintrin.h>
#include <smmintrin.h>
#include <map>
#include <set>
#include <shared_mutex>
#include <unordered_map>
#include "render_shared.h"
typedef D3D12_GPU_VIRTUAL_ADDRESS VA;
struct Stream { SIZE_T SizeInBytes; void* pPipelineStateSubobjectStream; };                   // D3D12_PIPELINE_STATE_STREAM_DESC
static const GUID DEVICE2 = {0x30baa41e, 0xb15b, 0x475c, {0xa0, 0xbb, 0x1a, 0xf5, 0xc5, 0xb6, 0x43, 0x28}};

// ---- Which GPU addresses the processor can reach ------------------------------------------------------------------
struct Mapped { u64 size; u8* cpu; ID3D12Resource* owner; };
static std::shared_mutex memMx; static std::map<VA, Mapped> mem;
static const GUID WATCH = {0x6b0e4c51, 0x9f0a, 0x4d57, {0x8a, 0x35, 0x10, 0x5e, 0x77, 0xd2, 0x41, 0x0c}};
struct Watcher final : IUnknown { LONG refs = 1; VA va = 0; ID3D12Resource* owner = nullptr; virtual ~Watcher() = default;       // destroyed together with the resource
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID i, void** o) override { if (i == __uuidof(IUnknown)) { *o = this; AddRef(); return S_OK; } *o = nullptr; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { LONG n = InterlockedDecrement(&refs); if (!n) { { std::unique_lock<std::shared_mutex> l(memMx); auto i = mem.find(va); if (i != mem.end() && i->second.owner == owner) mem.erase(i); } delete this; } return n; } };
static void noteMap(ID3D12Resource* r, void* p) {
    if (!p) return; VA va = r->GetGPUVirtualAddress(); if (!va) return;
    { std::shared_lock<std::shared_mutex> l(memMx); auto i = mem.find(va); if (i != mem.end() && i->second.owner == r && i->second.cpu == p) return; }
    D3D12_RESOURCE_DESC d = r->GetDesc(); if (d.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER) return;
    D3D12_HEAP_PROPERTIES h{}; D3D12_HEAP_FLAGS f; if (SUCCEEDED(r->GetHeapProperties(&h, &f)) && h.Type == D3D12_HEAP_TYPE_READBACK) return;
    bool fresh; { std::unique_lock<std::shared_mutex> l(memMx); auto& m = mem[va]; fresh = m.owner != r; m = {d.Width, (u8*)p, r}; }
    if (fresh) { auto w = new Watcher; w->va = va; w->owner = r; r->SetPrivateDataInterface(WATCH, w); w->Release(); }
}
static u8* reach(VA va, u64& room) { auto i = mem.upper_bound(va); if (i == mem.begin()) return nullptr; --i; u64 o = va - i->first; if (o >= i->second.size) return nullptr; room = i->second.size - o; return i->second.cpu + o; }

// ---- Descriptor heaps ---------------------------------------------------------------------------------------------
struct View12 { VA va = 0; u64 size = 0; }; struct Heap { SIZE_T cpu; u64 gpu; u32 count, step; std::vector<View12> v; };
static std::shared_mutex heapMx; static std::map<SIZE_T, std::shared_ptr<Heap>> heaps; static std::map<u64, std::shared_ptr<Heap>> visible;
static void noteHeap(ID3D12DescriptorHeap* h) {
    D3D12_DESCRIPTOR_HEAP_DESC d = h->GetDesc(); if (d.Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) return; SIZE_T c = h->GetCPUDescriptorHandleForHeapStart().ptr; bool vis = d.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; u64 gp = vis ? h->GetGPUDescriptorHandleForHeapStart().ptr : 0;
    { std::shared_lock<std::shared_mutex> l(heapMx); auto i = heaps.find(c); if (i != heaps.end() && i->second->count == d.NumDescriptors && i->second->gpu == gp) return; }
    ID3D12Device* dev; if (FAILED(h->GetDevice(__uuidof(ID3D12Device), (void**)&dev))) return; u32 step = dev->GetDescriptorHandleIncrementSize(d.Type); dev->Release();
    auto x = std::make_shared<Heap>(Heap{c, gp, d.NumDescriptors, step, std::vector<View12>(d.NumDescriptors)}); std::unique_lock<std::shared_mutex> l(heapMx); heaps[c] = x; if (vis) visible[gp] = x;
}
static View12* viewAt(SIZE_T c, u32& room) { auto i = heaps.upper_bound(c); if (i == heaps.begin()) return nullptr; --i; auto& h = *i->second; u64 k = (c - h.cpu) / h.step; if (k >= h.count) return nullptr; room = h.count - (u32)k; return &h.v[(size_t)k]; }
static void setView(SIZE_T c, VA va, u64 size) { std::shared_lock<std::shared_mutex> l(heapMx); u32 n; if (auto v = viewAt(c, n)) *v = {va, size}; }
static void copyViews(SIZE_T d, SIZE_T s, u32 n) { u32 a = 0, b = 0; auto p = viewAt(d, a), q = viewAt(s, b); if (!p) return; n = std::min(n, a); if (!q) { std::fill(p, p + n, View12{}); return; } std::copy(q, q + std::min(n, b), p); }

// ---- What each command list has bound --------------------------------------------------------------------------------
struct Range { VA va; u64 size; int arg; u32 entry; };     // size 0: open ended
struct Copy { VA to, from; u64 size; };
struct Arg { u8 kind = 0; u32 n = 0; u64 v = 0; };         // 1: constant buffer address, 2: table, 3: buffer address, 4: plain values
struct Part { int sim, batch; Arg arg[32]; void *pso, *sig; };
struct ListState { Arg arg[32]; void *pso = nullptr, *sig = nullptr; std::vector<Part> parts; std::vector<Copy> copies; };
static std::shared_mutex listMx; static std::unordered_map<void*, std::unique_ptr<ListState>> lists;
static ListState& stateOf(void* c) {
    static thread_local void* lc = nullptr; static thread_local ListState* ls = nullptr; if (c == lc) return *ls;
    { std::shared_lock<std::shared_mutex> l(listMx); auto i = lists.find(c); if (i != lists.end()) { lc = c; return *(ls = i->second.get()); } }
    std::unique_lock<std::shared_mutex> l(listMx); auto& p = lists[c]; if (!p) p = std::make_unique<ListState>(); lc = c; return *(ls = p.get());
}
static std::atomic<u64> nIndexed{0}, nPlain{0}, nIndirect{0}, nOurs{0}, nMissed{0}, nPatched{0}; static std::atomic<u32> biggest{0};

typedef ID3D12GraphicsCommandList CL; typedef ID3D12Device DV;
#define HK(ret, name, ...) static Hook<ret STDMETHODCALLTYPE(__VA_ARGS__)> name
HK(HRESULT, kReset, CL*, ID3D12CommandAllocator*, ID3D12PipelineState*); HK(void, kDrawI, CL*, UINT, UINT, UINT, INT, UINT); HK(void, kDrawP, CL*, UINT, UINT, UINT, UINT); HK(void, kInd, CL*, ID3D12CommandSignature*, UINT, ID3D12Resource*, UINT64, ID3D12Resource*, UINT64);
HK(void, kCopyB, CL*, ID3D12Resource*, UINT64, ID3D12Resource*, UINT64, UINT64); HK(void, kCopyR, CL*, ID3D12Resource*, ID3D12Resource*); HK(void, kHeaps, CL*, UINT, ID3D12DescriptorHeap* const*); HK(void, kRootSig, CL*, ID3D12RootSignature*); HK(void, kTable, CL*, UINT, D3D12_GPU_DESCRIPTOR_HANDLE); HK(void, kCbv, CL*, UINT, VA); HK(void, kSrv, CL*, UINT, VA);
HK(void, kVal, CL*, UINT, UINT, UINT); HK(void, kVals, CL*, UINT, UINT, const void*, UINT); HK(void, kPso, CL*, ID3D12PipelineState*); HK(HRESULT, kMkPso, DV*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**); HK(HRESULT, kMkSig, DV*, UINT, const void*, SIZE_T, REFIID, void**); HK(HRESULT, kMkPsoS, DV*, const Stream*, REFIID, void**);
HK(void, kExec, ID3D12CommandQueue*, UINT, ID3D12CommandList* const*); HK(HRESULT, kMapR, ID3D12Resource*, UINT, const D3D12_RANGE*, void**);
HK(HRESULT, kMkHeap, DV*, const D3D12_DESCRIPTOR_HEAP_DESC*, REFIID, void**); HK(void, kMkCbv, DV*, const D3D12_CONSTANT_BUFFER_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE); HK(void, kMkSrv, DV*, ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
HK(void, kCopyD, DV*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, D3D12_DESCRIPTOR_HEAP_TYPE); HK(void, kCopyS, DV*, UINT, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_DESCRIPTOR_HEAP_TYPE);

static void hookList(CL* c);
// Windows gives a command list a different set of functions depending on what is being recorded, so each new set is hooked when it appears.
static inline void look(CL* c) { static thread_local void* was[5]; void** v = *(void***)c; static const int k[5] = {13, 32, 38, 30, 40}; bool same = true; for (int i = 0; i < 5; i++) if (was[i] != v[k[i]]) { same = false; was[i] = v[k[i]]; } if (!same) hookList(c); }
static void drawn(CL* c, UINT n) {
    nIndexed++; if (n > biggest) biggest = n; if (!wanted[n & 8191]) return;
    try { std::vector<std::pair<int, int>> hits; { std::lock_guard<std::mutex> l(rigMx); for (size_t s = 0; s < sims.size(); s++) for (size_t b = 0; b < sims[s]->rig.batches.size(); b++) { auto& q = sims[s]->rig.batches[b]; if (n == q.count[0] || n == q.count[1] || n == q.count[2]) hits.push_back({(int)s, (int)b}); } } if (hits.empty()) return;
        nOurs++; auto& S = stateOf(c); for (auto& h : hits) { Part p{h.first, h.second, {}, S.pso, S.sig}; std::copy(S.arg, S.arg + 32, p.arg); S.parts.push_back(p); } } catch (...) {}
}
// The memory a part's draw call can read. Tables are read as late as possible, because they may be filled in after the call.
static std::vector<Range> rangesOf(const Part& p) {
    std::vector<Range> data; std::shared_lock<std::shared_mutex> l(heapMx);
    for (int i = 0; i < 32; i++) { auto& a = p.arg[i]; if (a.kind == 1 || a.kind == 3) data.push_back({a.v, 0, i, 0}); else if (a.kind == 2) { auto h = visible.upper_bound(a.v); if (h == visible.begin()) continue; --h; auto& H = *h->second; u64 k = (a.v - H.gpu) / H.step; for (u32 e = 0; e < 96 && k + e < H.count; e++) { auto v = H.v[(size_t)(k + e)]; if (v.va && v.size >= 96) data.push_back({v.va, v.size, i, e}); } } }
    return data;
}
#define LIST_HOOK(name, k, params, args, before) template <int I> static void STDMETHODCALLTYPE name params { if (enabled && !inside) { look(c); before; } k.orig[I] args; }
LIST_HOOK(dDrawI, kDrawI, (CL* c, UINT n, UINT i, UINT s, INT b, UINT f), (c, n, i, s, b, f), drawn(c, n))
LIST_HOOK(dDrawP, kDrawP, (CL* c, UINT n, UINT i, UINT s, UINT f), (c, n, i, s, f), nPlain++)
LIST_HOOK(dInd, kInd, (CL* c, ID3D12CommandSignature* g, UINT n, ID3D12Resource* a, UINT64 o, ID3D12Resource* b, UINT64 p), (c, g, n, a, o, b, p), nIndirect++)
LIST_HOOK(dHeaps, kHeaps, (CL* c, UINT n, ID3D12DescriptorHeap* const* h), (c, n, h), try { for (UINT i = 0; i < n; i++) if (h[i]) noteHeap(h[i]); } catch (...) {})
LIST_HOOK(dRootSig, kRootSig, (CL* c, ID3D12RootSignature* r), (c, r), auto& s = stateOf(c); if (s.sig != r) { s.sig = r; for (auto& a : s.arg) a = {}; })      // setting the same one again keeps everything bound
LIST_HOOK(dTable, kTable, (CL* c, UINT i, D3D12_GPU_DESCRIPTOR_HANDLE h), (c, i, h), if (i < 32) (stateOf(c).arg[i] = Arg{2, 0, h.ptr}))
LIST_HOOK(dCbv, kCbv, (CL* c, UINT i, VA v), (c, i, v), if (i < 32) (stateOf(c).arg[i] = Arg{1, 0, v}))
LIST_HOOK(dSrv, kSrv, (CL* c, UINT i, VA v), (c, i, v), if (i < 32) (stateOf(c).arg[i] = Arg{3, 0, v}))
LIST_HOOK(dVal, kVal, (CL* c, UINT i, UINT v, UINT o), (c, i, v, o), if (i < 32) (stateOf(c).arg[i] = Arg{4, 1, v}))
LIST_HOOK(dVals, kVals, (CL* c, UINT i, UINT n, const void* v, UINT o), (c, i, n, v, o), if (i < 32) (stateOf(c).arg[i] = Arg{4, n, n && v ? *(const u32*)v : 0u}))
LIST_HOOK(dPso, kPso, (CL* c, ID3D12PipelineState* p), (c, p), stateOf(c).pso = p)
static void copied(CL* c, VA to, VA from, u64 n) { if (to && from && n >= 96) { auto& q = stateOf(c).copies; if (q.size() < 20000) q.push_back({to, from, n}); } }
LIST_HOOK(dCopyB, kCopyB, (CL* c, ID3D12Resource* d, UINT64 o, ID3D12Resource* s, UINT64 p, UINT64 n), (c, d, o, s, p, n), if (d && s) copied(c, d->GetGPUVirtualAddress() + o, s->GetGPUVirtualAddress() + p, n))
LIST_HOOK(dCopyR, kCopyR, (CL* c, ID3D12Resource* d, ID3D12Resource* s), (c, d, s), if (d && s && d->GetGPUVirtualAddress() && s->GetGPUVirtualAddress()) copied(c, d->GetGPUVirtualAddress(), s->GetGPUVirtualAddress(), s->GetDesc().Width))
template <int I> static HRESULT STDMETHODCALLTYPE dReset(CL* c, ID3D12CommandAllocator* a, ID3D12PipelineState* p) { if (enabled) { auto& s = stateOf(c); for (auto& x : s.arg) x = {}; s.sig = nullptr; s.pso = p; s.parts.clear(); s.copies.clear(); } HRESULT h = kReset.orig[I](c, a, p); if (enabled && SUCCEEDED(h)) look(c); return h; }
template <int I> static HRESULT STDMETHODCALLTYPE dMapR(ID3D12Resource* r, UINT s, const D3D12_RANGE* g, void** o) { void* p = nullptr; HRESULT h = kMapR.orig[I](r, s, g, o ? o : &p); if (SUCCEEDED(h) && enabled && !s) try { noteMap(r, o ? *o : p); } catch (...) {} return h; }
template <int I> static HRESULT STDMETHODCALLTYPE dMkHeap(DV* d, const D3D12_DESCRIPTOR_HEAP_DESC* q, REFIID i, void** o) { HRESULT h = kMkHeap.orig[I](d, q, i, o); if (SUCCEEDED(h) && enabled && o && *o) try { ID3D12DescriptorHeap* x; if (SUCCEEDED(((IUnknown*)*o)->QueryInterface(__uuidof(ID3D12DescriptorHeap), (void**)&x))) { noteHeap(x); x->Release(); } } catch (...) {} return h; }
template <int I> static void STDMETHODCALLTYPE dMkCbv(DV* d, const D3D12_CONSTANT_BUFFER_VIEW_DESC* q, D3D12_CPU_DESCRIPTOR_HANDLE h) { if (enabled) setView(h.ptr, q ? q->BufferLocation : 0, q ? q->SizeInBytes : 0); kMkCbv.orig[I](d, q, h); }
template <int I> static void STDMETHODCALLTYPE dMkSrv(DV* d, ID3D12Resource* r, const D3D12_SHADER_RESOURCE_VIEW_DESC* q, D3D12_CPU_DESCRIPTOR_HANDLE h) {
    if (enabled) { VA va = 0; u64 n = 0; if (r && q && q->ViewDimension == D3D12_SRV_DIMENSION_BUFFER) { u32 st = q->Buffer.StructureByteStride ? q->Buffer.StructureByteStride : q->Format == DXGI_FORMAT_R32G32B32A32_FLOAT ? 16 : 4; va = r->GetGPUVirtualAddress() + q->Buffer.FirstElement * st; n = (u64)q->Buffer.NumElements * st; } setView(h.ptr, va, n); }
    kMkSrv.orig[I](d, r, q, h);
}
template <int I> static void STDMETHODCALLTYPE dCopyS(DV* d, UINT n, D3D12_CPU_DESCRIPTOR_HANDLE a, D3D12_CPU_DESCRIPTOR_HANDLE b, D3D12_DESCRIPTOR_HEAP_TYPE t) { if (enabled && t == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) { std::shared_lock<std::shared_mutex> l(heapMx); copyViews(a.ptr, b.ptr, n); } kCopyS.orig[I](d, n, a, b, t); }
template <int I> static void STDMETHODCALLTYPE dCopyD(DV* d, UINT nd, const D3D12_CPU_DESCRIPTOR_HANDLE* a, const UINT* an, UINT ns, const D3D12_CPU_DESCRIPTOR_HANDLE* b, const UINT* bn, D3D12_DESCRIPTOR_HEAP_TYPE t) {
    if (enabled && t == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV && a && b) { std::shared_lock<std::shared_mutex> l(heapMx); u32 st = heaps.empty() ? 32 : heaps.begin()->second->step; UINT i = 0, j = 0, x = 0, y = 0; while (i < nd && j < ns) { UINT A = an ? an[i] : 1, B = bn ? bn[j] : 1, n = std::min(A - x, B - y); if (n) copyViews(a[i].ptr + (SIZE_T)x * st, b[j].ptr + (SIZE_T)y * st, n); x += n; y += n; if (x >= A) { i++; x = 0; } if (y >= B) { j++; y = 0; } } }
    kCopyD.orig[I](d, nd, a, an, ns, b, bn, t);
}

// ---- Only for the diagnostic file: which vertex shader and data layout a draw call uses
static std::mutex codeMx; static std::unordered_map<void*, std::shared_ptr<Bytes>> codeOf; static std::unordered_map<u64, std::shared_ptr<Bytes>> codes; static size_t codeBytes = 0;
static void noteCode(void* o, const void* p, size_t n) { if (!o || !p || !n || n > (1 << 20) || nPatched) return; u64 h = fnv(p, n); std::lock_guard<std::mutex> l(codeMx); auto& c = codes[h]; if (!c) { if (codeBytes > (64 << 20)) return; codeBytes += n; c = std::make_shared<Bytes>((const u8*)p, (const u8*)p + n); } codeOf[o] = c; }
template <int I> static HRESULT STDMETHODCALLTYPE dMkPso(DV* d, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* q, REFIID i, void** o) { HRESULT h = kMkPso.orig[I](d, q, i, o); if (SUCCEEDED(h) && enabled && o && q) try { noteCode(*o, q->VS.pShaderBytecode, q->VS.BytecodeLength); } catch (...) {} return h; }
template <int I> static HRESULT STDMETHODCALLTYPE dMkSig(DV* d, UINT n, const void* p, SIZE_T z, REFIID i, void** o) { HRESULT h = kMkSig.orig[I](d, n, p, z, i, o); if (SUCCEEDED(h) && enabled && o) try { noteCode(*o, p, z); } catch (...) {} return h; }
template <int I> static HRESULT STDMETHODCALLTYPE dMkPsoS(DV* d, const Stream* q, REFIID i, void** o) { HRESULT h = kMkPsoS.orig[I](d, q, i, o);
    if (SUCCEEDED(h) && enabled && o && q) try { auto b = (const u8*)q->pPipelineStateSubobjectStream; for (size_t a = 0; b && a + 24 <= q->SizeInBytes; a += 8) { const void* p; size_t n; memcpy(&p, b + a + 8, 8); memcpy(&n, b + a + 16, 8); if (*(const u32*)(b + a) == 1 /* vertex shader */ && p && n > 32 && n < (1 << 20) && (size_t)p > 65536 && !IsBadReadPtr(p, 4) && !memcmp(p, "DXBC", 4)) { noteCode(*o, p, n); break; } } } catch (...) {} return h; }

// ---- Just before submission --------------------------------------------------------------------------------------------
struct Place { int arg; u32 entry; size_t at; int layout; }; static std::vector<Place> places;      // where matrices were found before
static std::unordered_map<const u8*, u64> written; static u32 lastFrame = ~0u, searches = 0; static LONGLONG lastTime = 0, quietUntil = 0; static bool stepped = false;
struct Found { u8* at; int layout, sim, batch; std::vector<float> m; };

// Second way: look for the bone lists in all memory the game writes for the graphics card. Every list of the avatar
// repeats some matrices in a fixed pattern, which other data does not.
struct Key { int sim, batch, a, b; }; struct Zone { u64 lo, hi; };
static std::map<VA, Zone> zones; static VA scanAt = 0; static u64 scanOff = 0, scanned = 0; static u32 sweeps = 0; static LONGLONG scanRest = 0;
static bool certain(const float* f, size_t n, const RigBatch& b, int layout) {
    if (!isPalette(f, n, b, {0, layout})) return false; size_t st = matrixStride(layout); int other = 0, equal = 0, rep = 0;
    for (size_t i = 1; i < b.slot.size(); i++) { if (b.same[i] != (int)i) { rep++; continue; } other++; equal += !memcmp(f + st * i, f + st * (i - 1), st * 4); } return rep >= 1 && other >= 3 && equal * 2 < other;
}
template <class F> static void scan(const u8* p, u64 n, const std::vector<Key>& keys, F hit) {
    constexpr size_t CH = 1 << 18, OV = 4096; alignas(16) static u8 buf[CH + OV]; const u8* q = (const u8*)(((size_t)p + 15) & ~(size_t)15); n -= std::min<u64>(n, q - p);
    for (u64 o = 0; o < n; o += CH) { size_t len = (size_t)std::min<u64>(CH + OV, n - o) & ~(size_t)63; for (size_t i = 0; i < len; i += 64) for (int k = 0; k < 64; k += 16) _mm_store_si128((__m128i*)(buf + i + k), _mm_stream_load_si128((__m128i*)(q + o + i + k)));
        const float* f = (const float*)buf; size_t N = len / 4; for (size_t i = 0; i + 12 <= N && i * 4 < CH; i += 4) { const float* m = f + i; float x = m[0] * m[0] + m[1] * m[1] + m[2] * m[2]; if (!(x > .25f && x < 4)) continue; float y = m[4] * m[4] + m[5] * m[5] + m[6] * m[6], z = m[0] * m[4] + m[1] * m[5] + m[2] * m[6]; if (!(std::fabs(x - y) < .02f * x && std::fabs(z) < .02f * x)) continue;
            for (auto& k : keys) for (int st = 12; st <= 16; st += 4) { size_t a = i + (size_t)k.a * st, b = i + (size_t)k.b * st; if (std::max(a, b) + st > N || memcmp(f + a, f + b, 16)) continue; auto& B = sims[k.sim]->rig.batches[k.batch]; for (int l = st == 12 ? 0 : 1; l < (st == 12 ? 1 : 3); l++) if (certain(m, N - i, B, l)) { hit((u8*)q + o + i * 4, k, l); l = 3; } } } }
}

// If nothing works: everything needed to see how this game hands bones to the graphics card.
template <class C> static void diagnose(const Part& p, const std::vector<Range>& data, C cpu) {
    Bytes o; auto put = [&](const char* t, const void* d, size_t n) { char h[16] = {}; strncpy(h, t, 11); u32 z = (u32)n; memcpy(h + 12, &z, 4); o.insert(o.end(), h, h + 16); o.insert(o.end(), (const u8*)d, (const u8*)d + n); };
    auto& b = sims[p.sim]->rig.batches[p.batch]; put("slots", b.slot.data(), b.slot.size() * 4); put("args", p.arg, sizeof p.arg); { std::lock_guard<std::mutex> l(codeMx); for (auto k : {std::make_pair("vertex", p.pso), std::make_pair("rootsig", p.sig)}) { auto i = codeOf.find(k.second); if (i != codeOf.end() && i->second) put(k.first, i->second->data(), i->second->size()); } }
    { std::shared_lock<std::shared_mutex> l(heapMx); for (int i = 0; i < 32; i++) if (p.arg[i].kind == 2) { auto h = visible.upper_bound(p.arg[i].v); if (h == visible.begin()) { put("noheap", &i, 4); continue; } --h; auto& H = *h->second; u64 k = (p.arg[i].v - H.gpu) / H.step, t[3] = {(u64)i, k, H.count}; put("table", t, sizeof t); if (k < H.count) put("views", &H.v[(size_t)k], (size_t)std::min<u64>(128, H.count - k) * sizeof(View12)); } }
    for (auto& r : data) { u64 room = 0; u8* q = cpu(r, room); u64 t[4] = {(u64)r.arg, r.entry, r.size, q ? room : 0}; put("range", t, sizeof t); if (q && o.size() < (6 << 20)) put("data", q, (size_t)std::min<u64>(room, 65536)); }
    std::vector<u64> m; for (auto& x : mem) { m.push_back(x.first); m.push_back(x.second.size); } put("memory", m.data(), m.size() * 8); saveDiagnostic(o);
}
static u64 sum(const std::vector<float>& m) { return fnv(m.data(), m.size() * 4); }
static void submit(ID3D12CommandList* const* cl, UINT n) {
    std::vector<ListState*> ls; bool any = false; { std::shared_lock<std::shared_mutex> l(listMx); for (UINT i = 0; i < n; i++) { auto k = lists.find(cl[i]); if (k == lists.end()) continue; ls.push_back(k->second.get()); any |= !k->second->parts.empty(); } }
    static std::mutex cMx; static std::map<VA, Copy> recent; { std::lock_guard<std::mutex> l(cMx); for (auto s : ls) { for (auto& c : s->copies) recent[c.to] = c; s->copies.clear(); } if (recent.size() > 60000) recent.clear(); }
    if (!any) return; std::lock_guard<std::mutex> lr(rigMx); std::shared_lock<std::shared_mutex> lm(memMx);
    u32 f = frames; LONGLONG now = ticks(); if (f != lastFrame || (!f && seconds(now - lastTime) > .006)) { lastFrame = f; stepped = false; for (auto& s : sims) s->begin(); }
    auto cpu = [&](const Range& r, u64& room) -> u8* { u8* p = reach(r.va, room); if (!p) { std::lock_guard<std::mutex> l(cMx); auto i = recent.upper_bound(r.va); if (i != recent.begin()) { --i; u64 o = r.va - i->first; if (o < i->second.size && (p = reach(i->second.from + o, room))) room = std::min(room, i->second.size - o); } } if (p && r.size) room = std::min(room, r.size); return p; };
    std::vector<Found> found; std::set<const u8*> taken; std::vector<Part> open; bool any2 = false;
    auto take = [&](u8* p, int layout, int sim, int batch) { auto& b = sims[sim]->rig.batches[batch]; size_t w = matrixStride(layout) * b.slot.size(); if (!taken.insert(p).second) return true; Found x{p, layout, sim, batch, {}}; x.m.resize(w); memcpy(x.m.data(), p, w * 4); auto o = written.find(p); if (o != written.end() && o->second == sum(x.m)) return true; if (!isPalette(x.m.data(), w, b, {0, layout})) { taken.erase(p); return false; } found.push_back(std::move(x)); return true; };
    for (auto s : ls) { for (auto& part : s->parts) { if ((size_t)part.sim >= sims.size()) continue; auto& b = sims[part.sim]->rig.batches[part.batch]; size_t k = b.slot.size(); bool hit = false; std::vector<Range> data = rangesOf(part);
            for (auto& pl : places) for (auto& r : data) if (r.arg == pl.arg && r.entry == pl.entry) { u64 room; u8* p = cpu(r, room); if (p && pl.at * 4 + matrixStride(pl.layout) * k * 4 <= room) hit |= take(p + pl.at * 4, pl.layout, part.sim, part.batch); }
            if (!hit && searches < 4000 && now >= quietUntil) { searches++;
                for (auto& r : data) { u64 room; u8* p = cpu(r, room); if (!p) continue; size_t len = (size_t)std::min<u64>(room, r.size ? 65536 : 16384) / 4; std::vector<float> copy(len); memcpy(copy.data(), p, len * 4); Palette q;
                    for (size_t from = 0; findPalette(copy.data(), len, b, from, q); from = q.at + matrixStride(q.layout) * k) { bool known = false; for (auto& pl : places) known |= pl.arg == r.arg && pl.entry == r.entry && pl.at == q.at && pl.layout == q.layout; if (!known && places.size() < 12) { places.push_back({r.arg, r.entry, q.at, q.layout}); if (places.size() == 1) sayRunning("Direct3D 12", q.layout); logf("physics: bone matrices at argument %d/%u, offset %zu", r.arg, r.entry, q.at * 4); } hit |= take(p + q.at * 4, q.layout, part.sim, part.batch); if (!r.size) break; } }
                if (!hit && places.empty() && searches % 200 == 0) { quietUntil = now + (LONGLONG)(1 / seconds(1)); static int told = 0; if (told++ < 3) { std::string t; char x[96]; for (int i = 0; i < 32; i++) if (part.arg[i].kind) { snprintf(x, sizeof x, " %d=%s", i, part.arg[i].kind == 1 ? "constants" : part.arg[i].kind == 2 ? "table" : part.arg[i].kind == 3 ? "buffer" : "values"); t += x; } t += "; data:"; for (auto& r : data) { u64 room = 0; bool c = cpu(r, room); snprintf(x, sizeof x, " %d/%u:%llu%s", r.arg, r.entry, (unsigned long long)r.size, c ? "" : "(gpu only)"); if (t.size() < 1500) t += x; } logf("physics: no bone matrices bound directly for a part with %zu bones; arguments:%s", k, t.c_str()); } } }
            if (hit) { nPatched++; any2 = true; } else open.push_back(part); }
        s->parts.clear(); }
    if (!open.empty() && !any2 && now >= scanRest) {
        std::vector<Key> keys; for (auto& p : open) { auto& b = sims[p.sim]->rig.batches[p.batch]; bool dup = false; for (auto& k : keys) dup |= sims[k.sim]->rig.batches[k.batch].slot == b.slot; if (dup) continue; for (size_t i = b.slot.size(); i-- > 1;) if (b.same[i] != (int)i) { keys.push_back({p.sim, p.batch, (int)i, b.same[i]}); break; } }
        size_t had = taken.size(); LONGLONG t0 = ticks(); auto late = [&](double ms) { return seconds(ticks() - t0) * 1000 > ms; };
        auto in = [&](VA va, Mapped& m, u64 lo, u64 hi) { hi = std::min(hi, m.size); if (lo >= hi) return; scanned += hi - lo; scan(m.cpu + lo, hi - lo, keys, [&](u8* p, const Key& k, int l) { if (!take(p, l, k.sim, k.batch)) return; u64 o = p - m.cpu; auto z = zones.find(va); if (z == zones.end()) { if (zones.empty()) { sayRunning("Direct3D 12", l); logf("physics: bone matrices found by searching, %llu bytes into a buffer of %llu", (unsigned long long)o, (unsigned long long)m.size); } if (zones.size() < 8) zones[va] = {o, o}; } else { z->second.lo = std::min(z->second.lo, o); z->second.hi = std::max(z->second.hi, o); } }); };
        for (auto& z : std::map<VA, Zone>(zones)) { auto m = mem.find(z.first); if (m == mem.end()) { zones.erase(z.first); continue; } const u64 M = 128 << 10; u64 lo = z.second.lo > M ? z.second.lo - M : 0; for (u64 o = lo & ~15ull; o < z.second.hi + M && !late(12); o += 1 << 20) in(z.first, m->second, o, std::min<u64>(o + (1 << 20) + 4096, z.second.hi + M)); }
        // Not where it was: first look through the rest of the same buffers, then everywhere.
        if (taken.size() == had) for (auto& z : std::map<VA, Zone>(zones)) { auto m = mem.find(z.first); if (m == mem.end()) continue; for (u64 o = 0; o < std::min<u64>(m->second.size, 64 << 20) && !late(25) && taken.size() == had; o += 1 << 20) in(z.first, m->second, o, o + (1 << 20) + 4096); }
        if (taken.size() == had && !mem.empty()) { auto m = mem.lower_bound(scanAt); if (m == mem.end()) { m = mem.begin(); scanOff = 0; } if (m->first != scanAt) scanOff = 0;
            while (!late(6)) { in(m->first, m->second, scanOff, scanOff + (1 << 20) + 4096); scanOff += 1 << 20; if (taken.size() != had) break; if (scanOff >= m->second.size) { scanOff = 0; if (++m == mem.end()) { m = mem.begin(); if (++sweeps % 6 == 0) { scanRest = now + (LONGLONG)(5 / seconds(1)); scanAt = m->first; static bool told = false; if (!told) { told = true; logf("physics: searched %llu MB in %zu buffers without finding the bone matrices; saving diagnostic.bin", (unsigned long long)(scanned >> 20), mem.size()); const Part* best = &open[0]; for (auto& p : open) if (sims[p.sim]->rig.batches[p.batch].slot.size() >= sims[best->sim]->rig.batches[best->batch].slot.size()) best = &p; diagnose(*best, rangesOf(*best), cpu); } break; } } } }
            scanAt = m->first; }
        if (taken.size() != had) nPatched += open.size(); else nMissed += open.size();
    } else if (!any2) nMissed += open.size();
    if (found.empty()) return; direct12 = true;
    for (auto& x : found) { auto& s = *sims[x.sim]; auto& b = s.rig.batches[x.batch]; size_t st = matrixStride(x.layout); bool real = false; for (size_t k = 0; k < b.slot.size(); k++) { Xf m = readMatrix(&x.m[st * k], x.layout); real |= len(m.t) > 1e-6f || std::fabs(m.m.c[0].x - 1) > 1e-6f; if (dot(m.m.c[0], cross(m.m.c[1], m.m.c[2])) < 0) { real = false; break; } }      // skip placeholders and mirror images
        if (real) for (size_t k = 0; k < b.slot.size(); k++) if (b.slot[k] < JOINT) s.capture(b.slot[k], readMatrix(&x.m[st * k], x.layout)); }
    static float dt = 1 / 60.f; if (!stepped) { dt = lastTime ? (float)seconds(now - lastTime) : 1 / 60.f; lastTime = now; stepped = true; }
    for (auto& s : sims) if (s->any) { s->advance(dt); saySkeleton(*s); }
    if (written.size() > 20000) written.clear();
    for (auto& x : found) { auto& s = *sims[x.sim]; auto& b = s.rig.batches[x.batch]; size_t st = matrixStride(x.layout); for (size_t k = 0; k < b.slot.size(); k++) writeMatrix(&x.m[st * k], x.layout, s.apply(b.slot[k], readMatrix(&x.m[st * k], x.layout))); memcpy(x.at, x.m.data(), x.m.size() * 4); written[x.at] = sum(x.m); }
}
static void hookList(CL* c);
template <int I> static void STDMETHODCALLTYPE dExec(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* l) {
    if (enabled && !inside) { Inside g; try { submit(l, n); } catch (...) {}
        static std::atomic<int> looks{0}; if (looks < 5000) { looks++; for (UINT i = 0; i < n; i++) { CL* c; if (l[i]->GetType() == D3D12_COMMAND_LIST_TYPE_DIRECT && SUCCEEDED(l[i]->QueryInterface(__uuidof(CL), (void**)&c))) { look(c); c->Release(); } } } }
    kExec.orig[I](q, n, l);
}

// ---- Connecting ------------------------------------------------------------------------------------------------------------
static void hookList(CL* c) {
    std::lock_guard<std::mutex> l(hookMx); attach(kPso, c, 25, DETOURS(dPso)); attach(kVal, c, 34, DETOURS(dVal)); attach(kVals, c, 36, DETOURS(dVals));
    attach(kReset, c, 10, DETOURS(dReset)); attach(kDrawP, c, 12, DETOURS(dDrawP)); attach(kDrawI, c, 13, DETOURS(dDrawI)); attach(kCopyB, c, 15, DETOURS(dCopyB)); attach(kCopyR, c, 17, DETOURS(dCopyR)); attach(kHeaps, c, 28, DETOURS(dHeaps)); attach(kRootSig, c, 30, DETOURS(dRootSig));
    attach(kTable, c, 32, DETOURS(dTable)); attach(kCbv, c, 38, DETOURS(dCbv)); attach(kSrv, c, 40, DETOURS(dSrv)); attach(kInd, c, 59, DETOURS(dInd));
}
static std::atomic<bool> connected{false};
static void hookDevice12(DV* d) {
    if (connected.exchange(true)) return; Inside g;
    { std::lock_guard<std::mutex> l(hookMx); attach(kMkHeap, d, 14, DETOURS(dMkHeap)); attach(kMkCbv, d, 17, DETOURS(dMkCbv)); attach(kMkSrv, d, 18, DETOURS(dMkSrv)); attach(kCopyD, d, 23, DETOURS(dCopyD)); attach(kCopyS, d, 24, DETOURS(dCopyS)); attach(kMkPso, d, 10, DETOURS(dMkPso)); attach(kMkSig, d, 16, DETOURS(dMkSig)); DV* d2; if (SUCCEEDED(d->QueryInterface(DEVICE2, (void**)&d2))) { attach(kMkPsoS, d2, 47, DETOURS(dMkPsoS)); d2->Release(); } }
    // Throw-away objects, only to learn where the functions of each kind of object are.
    D3D12_COMMAND_QUEUE_DESC qd{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0}; ID3D12CommandQueue* q = nullptr; ID3D12CommandAllocator* a = nullptr; CL* c = nullptr; ID3D12Resource* r = nullptr;
    if (SUCCEEDED(d->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&q))) { std::lock_guard<std::mutex> l(hookMx); attach(kExec, q, 10, DETOURS(dExec)); }
    if (SUCCEEDED(d->CreateCommandAllocator(qd.Type, __uuidof(ID3D12CommandAllocator), (void**)&a)) && SUCCEEDED(d->CreateCommandList(0, qd.Type, a, nullptr, __uuidof(CL), (void**)&c))) { hookList(c); c->Close(); }
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_UPLOAD, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 1, 1}; D3D12_RESOURCE_DESC rd{D3D12_RESOURCE_DIMENSION_BUFFER, 0, 256, 1, 1, 1, DXGI_FORMAT_UNKNOWN, {1, 0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_NONE};
    if (SUCCEEDED(d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, __uuidof(ID3D12Resource), (void**)&r))) { std::lock_guard<std::mutex> l(hookMx); attach(kMapR, r, 8, DETOURS(dMapR)); }
    if (r) r->Release(); if (c) c->Release(); if (a) a->Release(); if (q) q->Release();
    if (HMODULE x = GetModuleHandleW(L"dxgi")) if (auto mk = (HRESULT(WINAPI*)(REFIID, void**))(void*)GetProcAddress(x, "CreateDXGIFactory1")) { IUnknown* y = nullptr; if (SUCCEEDED(mk(__uuidof(IDXGIFactory1), (void**)&y))) { hookFactory(y); y->Release(); } }
    logf("physics: connected to Direct3D 12");
}
typedef HRESULT(WINAPI* Create12)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**); static Create12 oCreate12;
static HRESULT WINAPI hCreate12(IUnknown* a, D3D_FEATURE_LEVEL l, REFIID i, void** o) { HRESULT h = oCreate12(a, l, i, o); if (h == S_OK && o && *o && enabled && !connected) { DV* d; if (SUCCEEDED(((IUnknown*)*o)->QueryInterface(__uuidof(DV), (void**)&d))) { hookDevice12(d); d->Release(); } } return h; }
static bool hookModule() { static std::atomic<bool> done{false}; if (done) return true; HMODULE m = GetModuleHandleW(L"d3d12"); if (!m) return false; auto f = (void*)GetProcAddress(m, "D3D12CreateDevice"); if (!f || done.exchange(true)) return true; if (MH_CreateHook(f, (void*)hCreate12, (void**)&oCreate12) == MH_OK) MH_EnableHook(f); return true; }
static DWORD WINAPI watch(LPVOID) {
    int since = 0; for (int i = 0; i < 60000 && enabled; i++) { if (hookModule() && ++since == 100 && !connected) {      // the device was made some other way: learn the functions from one of our own
            DV* d = nullptr; if (oCreate12 && SUCCEEDED(oCreate12(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(DV), (void**)&d)) && d) { hookDevice12(d); d->Release(); } }
        if (connected && nIndexed + nPlain + nIndirect > 20000) break; Sleep(10); }
    for (int i = 0; i < 6; i++) { Sleep(i ? 60000 : 20000); std::string t; { std::lock_guard<std::mutex> l(rigMx); for (auto& s : sims) for (auto& b : s->rig.batches) if (t.size() < 300) t += " " + std::to_string(b.count[0]); }
        if (connected && (i < 3 || nPatched == 0 || i == 5)) logf("physics: %llu indexed, %llu plain, %llu indirect draws; avatar parts seen %llu, corrected %llu, missed %llu; frames %u; largest part drawn %u; avatar part sizes:%s", (unsigned long long)nIndexed, (unsigned long long)nPlain, (unsigned long long)nIndirect, (unsigned long long)nOurs, (unsigned long long)nPatched, (unsigned long long)nMissed, (unsigned)frames, (unsigned)biggest, t.c_str()); }
    return 0;
}
void install12() { hookModule(); if (HANDLE t = CreateThread(nullptr, 0, watch, nullptr, 0, nullptr)) CloseHandle(t); }
