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
#include <condition_variable>
#include <functional>
#include <thread>
#include <emmintrin.h>
#include <smmintrin.h>
#include <map>
#include <set>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include "render_shared.h"
typedef D3D12_GPU_VIRTUAL_ADDRESS VA;
struct Stream { SIZE_T SizeInBytes; void* pPipelineStateSubobjectStream; };                   // D3D12_PIPELINE_STATE_STREAM_DESC
static const GUID LIBRARY0 = {0xc64226a8, 0x9201, 0x46af, {0xb4, 0xcc, 0x53, 0xfb, 0x9f, 0xf7, 0x41, 0x4f}};
static const GUID LIBRARY1 = {0x80eabf42, 0x2568, 0x4e5e, {0xbd, 0x82, 0xc3, 0x7f, 0x86, 0x96, 0x1d, 0xc3}};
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

// ---- Descriptors --------------------------------------------------------------------------------------------------
// What every descriptor points at, by its own address. Heaps come and go, may be older than this mod or reuse each other's
// addresses, so none of this depends on knowing them. Written from many threads at once, hence no locks.
struct View12 { VA va = 0; u64 size = 0; u32 when = 0; };      // when: number of the draw call before which it was written
static std::atomic<u32> clock12{0};
struct Page { std::atomic<u64> id{0}; std::atomic<View12*> v{nullptr}; }; constexpr size_t PAGES = 1 << 16; static Page pages[PAGES]; static std::atomic<u32> viewStep{0};
static std::atomic<u64> nViews{0}, nCopied{0}, nBlank{0};
static View12* viewAt(SIZE_T c, bool make) {
    u32 st = viewStep; if (!st) return nullptr; u64 k = c / st, id = (k >> 8) + 1; for (size_t h = (size_t)(id * 0x9E3779B97F4A7C15ull >> 48), n = 0; n < 512; n++, h = (h + 1) & (PAGES - 1)) { auto& p = pages[h]; u64 is = p.id; if (!is) { if (!make) return nullptr; if (p.id.compare_exchange_strong(is, id)) is = id; }
        if (is == id) { View12* v = p.v; if (!v) { if (!make) return nullptr; auto x = new View12[256]; if (p.v.compare_exchange_strong(v, x)) v = x; else delete[] x; } return v + (k & 255); } }
    return nullptr;
}
static void setView(SIZE_T c, VA va, u64 size) {
#ifdef STALE                                                // test build: now and then a table entry changes without being noticed
    { static std::atomic<u32> k{0}; if (size >= 1024 && ++k % 97 == 0) return; }
#endif
    if (auto v = viewAt(c, va != 0)) { *v = {va, size, clock12}; if (va) nViews++; } }
static void copyViews(SIZE_T d, SIZE_T s, u32 n) { u32 st = viewStep; for (u32 i = 0; i < n; i++) { auto q = viewAt(s + (SIZE_T)i * st, false); View12 v = q ? *q : View12{}; if (v.va) nCopied++; else nBlank++; v.when = clock12; if (auto p = viewAt(d + (SIZE_T)i * st, v.va != 0)) *p = v; } }
struct Table { SIZE_T cpu = 0; u64 gpu = 0; u32 count = 0; };       // the heap a command list reads its tables from
static Table tableOf(ID3D12DescriptorHeap* h) { D3D12_DESCRIPTOR_HEAP_DESC d = h->GetDesc(); if (d.Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV || !(d.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)) return {}; return {h->GetCPUDescriptorHandleForHeapStart().ptr, h->GetGPUDescriptorHandleForHeapStart().ptr, d.NumDescriptors}; }

// ---- What each command list has bound --------------------------------------------------------------------------------
struct Range { VA va; u64 size; int arg; u32 entry; };     // size 0: open ended
struct Copy { VA to, from; u64 size; };
struct Arg { u8 kind = 0; u32 n = 0; u64 v = 0; };         // 1: constant buffer address, 2: table, 3: buffer address, 4: plain values
struct Seen { int arg; u32 entry; View12 v; }; struct Part { int sim, batch; u32 size; Arg arg[32]; void *pso, *sig; Table heap; u32 when; std::vector<Seen> seen; };      // seen: what its tables held at the time of the call
struct ListState { Arg arg[32]; void *pso = nullptr, *sig = nullptr; Table heap; std::vector<Part> parts; std::vector<Copy> copies; };
static std::shared_mutex listMx; static std::unordered_map<void*, std::unique_ptr<ListState>> lists;
static ListState& stateOf(void* c) {
    static thread_local void* lc = nullptr; static thread_local ListState* ls = nullptr; if (c == lc) return *ls;
    { std::shared_lock<std::shared_mutex> l(listMx); auto i = lists.find(c); if (i != lists.end()) { lc = c; return *(ls = i->second.get()); } }
    std::unique_lock<std::shared_mutex> l(listMx); auto& p = lists[c]; if (!p) p = std::make_unique<ListState>(); lc = c; return *(ls = p.get());
}
static std::atomic<u64> nLists{0}, nWaited{0}, nSearch{0}; static double searchTime = 0, workTime = 0; static u32 frameNo = 0; static std::atomic<u64> nIndexed{0}, nPlain{0}, nIndirect{0}, nOurs{0}, nMissed{0}, nPatched{0}; static std::atomic<u32> biggest{0};

typedef ID3D12GraphicsCommandList CL; typedef ID3D12Device DV;
#define HK(ret, name, ...) static Hook<ret STDMETHODCALLTYPE(__VA_ARGS__)> name
HK(HRESULT, kReset, CL*, ID3D12CommandAllocator*, ID3D12PipelineState*); HK(void, kDrawI, CL*, UINT, UINT, UINT, INT, UINT); HK(void, kDrawP, CL*, UINT, UINT, UINT, UINT); HK(void, kInd, CL*, ID3D12CommandSignature*, UINT, ID3D12Resource*, UINT64, ID3D12Resource*, UINT64);
HK(void, kCopyB, CL*, ID3D12Resource*, UINT64, ID3D12Resource*, UINT64, UINT64); HK(void, kCopyR, CL*, ID3D12Resource*, ID3D12Resource*); HK(void, kHeaps, CL*, UINT, ID3D12DescriptorHeap* const*); HK(void, kRootSig, CL*, ID3D12RootSignature*); HK(void, kTable, CL*, UINT, D3D12_GPU_DESCRIPTOR_HANDLE); HK(void, kCbv, CL*, UINT, VA); HK(void, kSrv, CL*, UINT, VA);
HK(void, kVal, CL*, UINT, UINT, UINT); HK(void, kVals, CL*, UINT, UINT, const void*, UINT); HK(void, kPso, CL*, ID3D12PipelineState*); HK(HRESULT, kMkPso, DV*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**); HK(HRESULT, kMkSig, DV*, UINT, const void*, SIZE_T, REFIID, void**); HK(HRESULT, kMkPsoS, DV*, const Stream*, REFIID, void**);
HK(void, kExec, ID3D12CommandQueue*, UINT, ID3D12CommandList* const*); HK(HRESULT, kMapR, ID3D12Resource*, UINT, const D3D12_RANGE*, void**);
HK(void, kMkCbv, DV*, const D3D12_CONSTANT_BUFFER_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE); HK(void, kMkSrv, DV*, ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
HK(void, kCopyD, DV*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, D3D12_DESCRIPTOR_HEAP_TYPE); HK(void, kCopyS, DV*, UINT, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_DESCRIPTOR_HEAP_TYPE);

static void hookList(CL* c);
// Windows gives a command list a different set of functions depending on what is being recorded, so each new set is hooked when it appears.
static inline void look(CL* c) { static thread_local void* was[5]; void** v = *(void***)c; static const int k[5] = {13, 32, 38, 30, 40}; bool same = true; for (int i = 0; i < 5; i++) if (was[i] != v[k[i]]) { same = false; was[i] = v[k[i]]; } if (!same) hookList(c); }
static void keepTables(Part& p); static std::atomic<bool> listsWork{false}; static std::atomic<u64> nLists0{0}, nStrips{0};
static void drawn(CL* c, UINT n) {
    nIndexed++; clock12++; if (n > biggest) biggest = n; if (!wanted[n & 8191]) return;
    try { std::vector<std::pair<int, int>> hits; { std::lock_guard<std::mutex> l(rigMx); for (size_t s = 0; s < sims.size(); s++) for (size_t b = 0; b < sims[s]->rig.batches.size(); b++) { auto& q = sims[s]->rig.batches[b]; if (n == q.count[0] || n == q.count[1] || n == q.count[2]) hits.push_back({(int)s, (int)b}); } } if (hits.empty()) return;
        { bool list = false; for (auto& h : hits) list |= sims[h.first]->rig.batches[h.second].count[0] == n; if (list) hits.erase(std::remove_if(hits.begin(), hits.end(), [&](auto& h) { return sims[h.first]->rig.batches[h.second].count[0] != n; }), hits.end()); }
        // Each part has three possible sizes, by how it is drawn. The game uses one of them; the others only match other things by chance.
        { bool list = false; for (auto& h : hits) list |= sims[h.first]->rig.batches[h.second].count[0] == n; if (list) nLists0++; else if (listsWork) { nStrips++; return; } }
        nOurs++; auto& S = stateOf(c); for (auto& h : hits) { Part p{h.first, h.second, n, {}, S.pso, S.sig, S.heap, clock12, {}}; std::copy(S.arg, S.arg + 32, p.arg); keepTables(p); S.parts.push_back(std::move(p)); } } catch (...) {}
}
// The memory a part's draw call can read. Tables are read as late as possible, because they may be filled in after the call.
// Which registers a vertex shader reads buffers from, out of its compiled code (declarations of DXBC, or the validation data of DXIL).
struct Use { bool srv; u32 space, lo, hi; }; static std::shared_mutex useMx; static std::unordered_map<void*, std::shared_ptr<std::vector<Use>>> uses;
static std::unordered_map<u64, std::shared_ptr<std::vector<std::pair<int, u32>>>> exactOf;      // by pipeline and root signature
static std::shared_ptr<std::vector<Use>> readUses(const u8* p, size_t n) {
    auto at = [&](size_t o) { u32 v = 0; if (o + 4 <= n) memcpy(&v, p + o, 4); return v; }; if (n < 32 || memcmp(p, "DXBC", 4)) return nullptr; auto out = std::make_shared<std::vector<Use>>(); bool ok = false; u32 count = std::min(at(28), 64u);
    for (u32 c = 0; c < count; c++) { size_t o = at(32 + 4 * c); if (o + 8 > n) continue; size_t len = at(o + 4), d = o + 8, end = std::min(n, d + len);
        if (!memcmp(p + o, "SHEX", 4) || !memcmp(p + o, "SHDR", 4)) { ok = true; bool five1 = (at(d) & 255) == 0x51; for (size_t t = d + 8; t + 4 <= end;) { u32 w = at(t), op = w & 0x7ff, l = op == 0x35 ? at(t + 4) : (w >> 24) & 127; if (!l) break;
                if ((op == 0x59 || op == 0x58 || op == 0xa1 || op == 0xa2) && l >= 3) { if (five1 && l >= 6) out->push_back({op != 0x59, at(t + 4 * (l - 1)), at(t + 12), at(t + 16)}); else out->push_back({op != 0x59, 0, at(t + 8), at(t + 8)}); } t += 4 * (size_t)l; } }
        else if (!memcmp(p + o, "PSV0", 4)) { ok = true; size_t t = d + 4 + at(d); u32 k = at(t), z = at(t + 4); if (k && z >= 16) for (u32 i = 0; i < k && t + 8 + (size_t)z * (i + 1) <= end; i++) { size_t q = t + 8 + (size_t)z * i; u32 kind = at(q); if (kind >= 2 && kind <= 5) out->push_back({kind != 2, at(q + 4), at(q + 8), at(q + 12)}); } } }
    return ok ? out : nullptr;
}
static std::atomic<u32> nPso{0}, nPsoRead{0}, nPsoLib{0};
static void noteUses(void* o, const void* p, size_t n) {
#ifdef NO_SHADER                                            // test build: as if the shaders could not be read
    return;
#endif
    auto u = o && p ? readUses((const u8*)p, n) : nullptr; nPso++; nPsoRead += !!u; std::unique_lock<std::shared_mutex> l(useMx); uses[o] = u; exactOf.clear(); }
// Which entries of each table a root signature really gives to the shaders. What lies beyond belongs to other draw calls.
struct Reg { int arg; u32 at, count, space, base; bool srv; }; struct Layout12 { std::vector<std::pair<u32, u32>> spans[32]; std::vector<Reg> regs; }; static std::shared_mutex sigMx; static std::unordered_map<void*, std::shared_ptr<Layout12>> sigs;
static void noteSignature(void* o, const void* p, size_t n) {
    typedef HRESULT(WINAPI* Read)(LPCVOID, SIZE_T, REFIID, void**); static Read read = (Read)(void*)GetProcAddress(GetModuleHandleW(L"d3d12"), "D3D12CreateVersionedRootSignatureDeserializer"); if (!read || !o || !p) return;
#ifdef NO_LAYOUT                                            // test build: as if the game had made its root signatures before the mod was there
    return;
#endif
    ID3D12VersionedRootSignatureDeserializer* z = nullptr; if (FAILED(read(p, n, __uuidof(ID3D12VersionedRootSignatureDeserializer), (void**)&z)) || !z) return; const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* q = nullptr; auto L = std::make_shared<Layout12>();
    if (SUCCEEDED(z->GetRootSignatureDescAtVersion(D3D_ROOT_SIGNATURE_VERSION_1_0, &q)) && q) { auto& D = q->Desc_1_0; for (u32 i = 0; i < D.NumParameters && i < 32; i++) { auto& a = D.pParameters[i]; if (a.ShaderVisibility != D3D12_SHADER_VISIBILITY_ALL && a.ShaderVisibility != D3D12_SHADER_VISIBILITY_VERTEX) continue;
            if (a.ParameterType == D3D12_ROOT_PARAMETER_TYPE_CBV || a.ParameterType == D3D12_ROOT_PARAMETER_TYPE_SRV) L->regs.push_back({(int)i, 0, 1, a.Descriptor.RegisterSpace, a.Descriptor.ShaderRegister, a.ParameterType == D3D12_ROOT_PARAMETER_TYPE_SRV});
            if (a.ParameterType != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) continue; u32 at = 0;
            for (u32 k = 0; k < a.DescriptorTable.NumDescriptorRanges; k++) { auto& g = a.DescriptorTable.pDescriptorRanges[k]; if (g.OffsetInDescriptorsFromTableStart != D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND) at = g.OffsetInDescriptorsFromTableStart; u32 c = std::min(g.NumDescriptors, 4096u); if (g.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_CBV || g.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SRV) L->spans[i].push_back({at, at + c}), L->regs.push_back({(int)i, at, c, g.RegisterSpace, g.BaseShaderRegister, g.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SRV}); at += c; } }
        { std::unique_lock<std::shared_mutex> l(sigMx); sigs[o] = L; } std::unique_lock<std::shared_mutex> l(useMx); exactOf.clear(); }
    z->Release();
}
static std::shared_ptr<Layout12> layoutOf(void* sig) { std::shared_lock<std::shared_mutex> l(sigMx); auto i = sigs.find(sig); return i == sigs.end() ? nullptr : i->second; }
// The table entries this pipeline's vertex shader reads, and no others. Null if the shader or the layout is not known.
static std::shared_ptr<std::vector<std::pair<int, u32>>> exact(const Part& p, const Layout12* L) {
    if (!L || !p.pso) return nullptr; u64 key = (u64)(size_t)p.pso * 0x9E3779B97F4A7C15ull ^ (u64)(size_t)p.sig; std::shared_ptr<std::vector<Use>> u;
    { std::shared_lock<std::shared_mutex> l(useMx); auto i = exactOf.find(key); if (i != exactOf.end()) return i->second; auto j = uses.find(p.pso); if (j != uses.end()) u = j->second; } if (!u) return nullptr;
    auto out = std::make_shared<std::vector<std::pair<int, u32>>>(); for (auto& a : *u) for (auto& g : L->regs) { if (g.srv != a.srv || g.space != a.space || a.hi < g.base) continue; u64 lo = std::max(a.lo, g.base), hi = std::min<u64>(std::min<u64>(a.hi, (u64)g.base + g.count - 1), lo + 63); for (u64 x = lo; x <= hi; x++) out->push_back({g.arg, g.at + (u32)(x - g.base)}); }
    std::unique_lock<std::shared_mutex> l(useMx); exactOf[key] = out; return out;
}
static bool rangeAt(const Part& p, const Layout12* L, int i, u32 e, Range& r) {
#ifdef SEARCH_ONLY                                          // test build: pretend the game hides its bone data
    return false;
#endif
    auto& a = p.arg[i]; if (a.kind == 1 || a.kind == 3) { r = {a.v, 0, i, 0}; return !e; }
    if (L) { bool in = false; for (auto& s : L->spans[i]) in |= e >= s.first && e < s.second; if (!in) return false; }
    if (a.kind != 2 || a.v < p.heap.gpu) return false; u64 k = (a.v - p.heap.gpu) / viewStep + e; if (k >= p.heap.count) return false; auto v = viewAt(p.heap.cpu + (SIZE_T)k * viewStep, false); if (!v || !v->va || v->size < 96) return false; r = {v->va, v->size, i, e}; return true;
}
static void keepTables(Part& p) {
#ifndef SEARCH_ONLY
    auto L = layoutOf(p.sig); if (!viewStep) return; const std::vector<std::pair<u32, u32>> all{{0, 64}};
    for (int i = 0; i < 32; i++) if (p.arg[i].kind == 2 && p.arg[i].v >= p.heap.gpu) for (auto& s : L ? L->spans[i] : all) for (u32 e = s.first; e < std::min(s.second, s.first + 64); e++) { u64 k = (p.arg[i].v - p.heap.gpu) / viewStep + e; if (k >= p.heap.count) break; auto v = viewAt(p.heap.cpu + (SIZE_T)k * viewStep, false); if (v && v->va && v->size >= 48 * 10) p.seen.push_back({i, e, *v}); }
#endif
}
// Tables lie one after the other: what comes after the start of the next one is not this one's.
static bool bounds = false;      // matrices have been found that way, so nothing beyond is ever used
static bool beyond(const Part& p, int i, u32 e) { if (p.arg[i].kind != 2) return false; for (int k = 0; k < 32; k++) if (k != i && p.arg[k].kind == 2 && p.arg[k].v > p.arg[i].v && (p.arg[k].v - p.arg[i].v) / viewStep <= e) return true; return false; }
static std::vector<Range> rangesOf(const Part& p, u32 depth) { std::vector<Range> data; Range r; auto L = layoutOf(p.sig); if (!L && bounds) depth = std::min(depth, 64u); for (int i = 0; i < 32; i++) if (p.arg[i].kind) for (u32 e = 0; e < (p.arg[i].kind == 2 ? depth : 1); e++) if (rangeAt(p, L.get(), i, e, r)) data.push_back(r); return data; }
#define LIST_HOOK(name, k, params, args, before) template <int I> static void STDMETHODCALLTYPE name params { if (enabled && !inside) { look(c); before; } k.orig[I] args; }
LIST_HOOK(dDrawI, kDrawI, (CL* c, UINT n, UINT i, UINT s, INT b, UINT f), (c, n, i, s, b, f), drawn(c, n))
LIST_HOOK(dDrawP, kDrawP, (CL* c, UINT n, UINT i, UINT s, UINT f), (c, n, i, s, f), nPlain++)
LIST_HOOK(dInd, kInd, (CL* c, ID3D12CommandSignature* g, UINT n, ID3D12Resource* a, UINT64 o, ID3D12Resource* b, UINT64 p), (c, g, n, a, o, b, p), nIndirect++)
LIST_HOOK(dHeaps, kHeaps, (CL* c, UINT n, ID3D12DescriptorHeap* const* h), (c, n, h), if (viewStep) { for (UINT i = 0; i < n; i++) if (h[i]) { auto t = tableOf(h[i]); if (t.count) stateOf(c).heap = t; } })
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
template <int I> static HRESULT STDMETHODCALLTYPE dReset(CL* c, ID3D12CommandAllocator* a, ID3D12PipelineState* p) { if (enabled) { auto& s = stateOf(c); for (auto& x : s.arg) x = {}; s.sig = nullptr; s.heap = {}; s.pso = p; s.parts.clear(); s.copies.clear(); } HRESULT h = kReset.orig[I](c, a, p); if (enabled && SUCCEEDED(h)) look(c); return h; }
template <int I> static HRESULT STDMETHODCALLTYPE dMapR(ID3D12Resource* r, UINT s, const D3D12_RANGE* g, void** o) { void* p = nullptr; HRESULT h = kMapR.orig[I](r, s, g, o ? o : &p); if (SUCCEEDED(h) && enabled && !s) try { noteMap(r, o ? *o : p); } catch (...) {} return h; }
template <int I> static void STDMETHODCALLTYPE dMkCbv(DV* d, const D3D12_CONSTANT_BUFFER_VIEW_DESC* q, D3D12_CPU_DESCRIPTOR_HANDLE h) { if (enabled) setView(h.ptr, q ? q->BufferLocation : 0, q ? q->SizeInBytes : 0); kMkCbv.orig[I](d, q, h); }
template <int I> static void STDMETHODCALLTYPE dMkSrv(DV* d, ID3D12Resource* r, const D3D12_SHADER_RESOURCE_VIEW_DESC* q, D3D12_CPU_DESCRIPTOR_HANDLE h) {
    if (enabled) { VA va = 0; u64 n = 0; if (r && q && q->ViewDimension == D3D12_SRV_DIMENSION_BUFFER) { u32 st = q->Buffer.StructureByteStride ? q->Buffer.StructureByteStride : q->Format == DXGI_FORMAT_R32G32B32A32_FLOAT ? 16 : 4; va = r->GetGPUVirtualAddress() + q->Buffer.FirstElement * st; n = (u64)q->Buffer.NumElements * st; } setView(h.ptr, va, n); }
    kMkSrv.orig[I](d, r, q, h);
}
template <int I> static void STDMETHODCALLTYPE dCopyS(DV* d, UINT n, D3D12_CPU_DESCRIPTOR_HANDLE a, D3D12_CPU_DESCRIPTOR_HANDLE b, D3D12_DESCRIPTOR_HEAP_TYPE t) { if (enabled && t == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) copyViews(a.ptr, b.ptr, n); kCopyS.orig[I](d, n, a, b, t); }
template <int I> static void STDMETHODCALLTYPE dCopyD(DV* d, UINT nd, const D3D12_CPU_DESCRIPTOR_HANDLE* a, const UINT* an, UINT ns, const D3D12_CPU_DESCRIPTOR_HANDLE* b, const UINT* bn, D3D12_DESCRIPTOR_HEAP_TYPE t) {
    if (enabled && t == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV && a && b) { u32 st = viewStep; UINT i = 0, j = 0, x = 0, y = 0; while (i < nd && j < ns) { UINT A = an ? an[i] : 1, B = bn ? bn[j] : 1, n = std::min(A - x, B - y); if (n) copyViews(a[i].ptr + (SIZE_T)x * st, b[j].ptr + (SIZE_T)y * st, n); x += n; y += n; if (x >= A) { i++; x = 0; } if (y >= B) { j++; y = 0; } } }
    kCopyD.orig[I](d, nd, a, an, ns, b, bn, t);
}

// ---- Only for the diagnostic file: which vertex shader and data layout a draw call uses
static std::mutex codeMx; static std::unordered_map<void*, std::shared_ptr<Bytes>> codeOf; static std::unordered_map<u64, std::shared_ptr<Bytes>> codes; static size_t codeBytes = 0;
static void noteCode(void* o, const void* p, size_t n) { if (!o || !p || !n || n > (1 << 20) || nPatched) return; u64 h = fnv(p, n); std::lock_guard<std::mutex> l(codeMx); auto& c = codes[h]; if (!c) { if (codeBytes > (64 << 20)) return; codeBytes += n; c = std::make_shared<Bytes>((const u8*)p, (const u8*)p + n); } codeOf[o] = c; }
template <int I> static HRESULT STDMETHODCALLTYPE dMkPso(DV* d, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* q, REFIID i, void** o) { HRESULT h = kMkPso.orig[I](d, q, i, o); if (SUCCEEDED(h) && enabled && o && q) try { noteUses(*o, q->VS.pShaderBytecode, q->VS.BytecodeLength); noteCode(*o, q->VS.pShaderBytecode, q->VS.BytecodeLength); } catch (...) {} return h; }
template <int I> static HRESULT STDMETHODCALLTYPE dMkSig(DV* d, UINT n, const void* p, SIZE_T z, REFIID i, void** o) { HRESULT h = kMkSig.orig[I](d, n, p, z, i, o); if (SUCCEEDED(h) && enabled && o) try { noteSignature(*o, p, z); noteCode(*o, p, z); } catch (...) {} return h; }
static void noteStream(void* o, const Stream* q) {
    auto b = (const u8*)q->pPipelineStateSubobjectStream; for (size_t a = 0; b && a + 24 <= q->SizeInBytes; a += 8) { const void* p; size_t n; memcpy(&p, b + a + 8, 8); memcpy(&n, b + a + 16, 8); if (*(const u32*)(b + a) == 1 /* vertex shader */ && p && n > 32 && n < (1 << 20) && (size_t)p > 65536 && !IsBadReadPtr(p, 4) && !memcmp(p, "DXBC", 4)) { noteUses(o, p, n); noteCode(o, p, n); break; } }
}
template <int I> static HRESULT STDMETHODCALLTYPE dMkPsoS(DV* d, const Stream* q, REFIID i, void** o) { HRESULT h = kMkPsoS.orig[I](d, q, i, o); if (SUCCEEDED(h) && enabled && o && q) try { noteStream(*o, q); } catch (...) {} return h; }
// Pipelines stored on disk are loaded by name, but their description comes along.
HK(HRESULT, kLoad, IUnknown*, LPCWSTR, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**); HK(HRESULT, kLoadS, IUnknown*, LPCWSTR, const Stream*, REFIID, void**);
template <int I> static HRESULT STDMETHODCALLTYPE dLoad(IUnknown* t, LPCWSTR w, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* q, REFIID i, void** o) { HRESULT h = kLoad.orig[I](t, w, q, i, o); if (SUCCEEDED(h) && enabled && o && q) try { nPsoLib++; noteUses(*o, q->VS.pShaderBytecode, q->VS.BytecodeLength); noteCode(*o, q->VS.pShaderBytecode, q->VS.BytecodeLength); } catch (...) {} return h; }
template <int I> static HRESULT STDMETHODCALLTYPE dLoadS(IUnknown* t, LPCWSTR w, const Stream* q, REFIID i, void** o) { HRESULT h = kLoadS.orig[I](t, w, q, i, o); if (SUCCEEDED(h) && enabled && o && q) try { nPsoLib++; noteStream(*o, q); } catch (...) {} return h; }

// ---- Just before submission --------------------------------------------------------------------------------------------
struct Shape { size_t at; int layout; u32 hits; }; static std::vector<Shape> shapes;      // where in a buffer matrices were found before
struct Learnt { u32 draws = 0; std::map<std::pair<int, u32>, u32> hits; }; static std::unordered_map<void*, Learnt> learnt;      // for pipelines whose shader is not known: which entries keep leading to the matrices
static u64 nExact = 0, nTried = 0, nOther = 0, nLearnt = 0, nEarlier = 0, nNear = 0, nWeak = 0, nSteps = 0, nSame = 0, nEarly = 0, nOtherPose = 0, nUnknown = 0, nChecked = 0, nBroken = 0, nFailed = 0, nOld = 0, nLost = 0, nLostIn = 0, nLostParts = 0, nUnfinished = 0, nShared = 0, nSweeps = 0, nSwept = 0, listHits = 0, stripHits = 0, nSplit = 0; static double wavered = 0, usualSum = 0; static std::unordered_set<void*> trusted;      // pipelines whose own registers have led to the matrices
static u32 lastFrame = ~0u, searches = 0; static LONGLONG lastTime = 0, quietUntil = 0; static u64 nDirect = 0;
// Copies out of memory that is meant for the graphics card, where ordinary reads are very slow.
static void pull(void* to, const u8* p, size_t n) {
    alignas(16) u8 b[64]; const u8* line = (const u8*)((size_t)p & ~(size_t)63); u8* o = (u8*)to; for (size_t skip = p - line; n; line += 64, skip = 0) { size_t k = std::min(n, 64 - skip); if (k < 64) memcpy(b, line + skip, k), memcpy(o, b, k); else { for (int i = 0; i < 64; i += 16) _mm_store_si128((__m128i*)(b + i), _mm_stream_load_si128((__m128i*)(line + i))); memcpy(o, b, 64); } o += k; n -= k; }
}
static std::set<int> lostNow; static std::map<std::string, std::pair<u64, std::set<int>>> lostHow;      // draws of a size only the avatar has, without a list
static std::unordered_map<const u8*, std::pair<u64, u32>> poseAt;            // which pose the list at an address was corrected for
struct Wrote { const u8* at; u32 frame; size_t mark; std::vector<float> m; }; static std::vector<Wrote> wrote;      // samples of corrected lists, looked at again a frame later
struct Found { u8* at; int layout, sim, batch; std::vector<float> m; };

// Second way: look for the bone lists in all memory the game writes for the graphics card. Every list of the avatar
// repeats some matrices in a fixed pattern, which other data does not.
struct Key { int sim, batch, a, b; }; struct Spot { u8* at; int key, layout; };      // layout -1: already corrected
// Where lists were found: which offsets within 256 bytes they start at, and which stretches of the buffer recent frames used.
struct Home { struct Span { u32 frame; u64 lo, hi; }; std::vector<Span> recent; u64 advance = 0; std::map<u32, int> phases; };
static std::map<VA, Home> homes; static int foundLayout = -1; static VA scanAt = 0; static u64 scanOff = 0, scanned = 0; static u32 sweeps = 0; static LONGLONG scanRest = 0;
static bool certain(const float* f, size_t n, const RigBatch& b, int layout) {
    if (!isPalette(f, n, b, {0, layout})) return false; size_t st = matrixStride(layout); int other = 0, equal = 0, rep = 0;
    for (size_t i = 1; i < b.slot.size(); i++) { if (b.same[i] != (int)i) { rep++; continue; } other++; equal += !memcmp(f + st * i, f + st * (i - 1), st * 4); } return rep >= 1 && other >= 3 && equal * 2 < other;
}
// No vertex uses the four repeats in a list. This pattern there says "already corrected", in the data itself:
// whatever happens to the memory afterwards, a list can never be corrected twice.
static const float STAMP[12] = {0, 0, 0, 0, 0, 0, 0, 7.0625e-12f, 0, 0, 0, 5.03125e-12f};
constexpr size_t MARK = 9;                                  // the last of the four repeats
static bool stamped(const float* f, const RigBatch& b, int layout) { return b.slot.size() > MARK && !memcmp(f + matrixStride(layout) * MARK, STAMP, sizeof STAMP); }

constexpr size_t OVERLAP = 4096;
static void scan(const u8* p, u64 n, const std::vector<Key>& keys, std::vector<Spot>& out, const std::vector<u32>& phases) {
    constexpr size_t CH = 1 << 17; alignas(16) static thread_local u8 buf[CH + OVERLAP]; const u8* q = (const u8*)(((size_t)p + 15) & ~(size_t)15); n -= std::min<u64>(n, q - p);
    auto test = [&](const float* m, size_t N, const u8* at, int onlyLayout) { float x = m[0] * m[0] + m[1] * m[1] + m[2] * m[2]; if (!(x > .25f && x < 4)) return; float y = m[4] * m[4] + m[5] * m[5] + m[6] * m[6], z = m[0] * m[4] + m[1] * m[5] + m[2] * m[6]; if (!(std::fabs(x - y) < .02f * x && std::fabs(z) < .02f * x)) return;
        for (size_t w = 0; w < keys.size(); w++) { auto& k = keys[w]; for (int st = 12; st <= 16; st += 4) { if (onlyLayout >= 0 && (onlyLayout == 0) != (st == 12)) continue; auto& B = sims[k.sim]->rig.batches[k.batch]; if (B.slot.size() * st > N || (m[(size_t)k.a * st] == 0 && m[(size_t)k.a * st + 5] == 0 && m[(size_t)k.a * st + 1] == 0) || memcmp(m + (size_t)k.a * st, m + (size_t)k.b * st, 48)) continue;
            if (stamped(m, B, st == 12 ? 0 : 1)) { out.push_back({(u8*)at, (int)w, -1}); continue; }
            for (int l = st == 12 ? 0 : 1; l < (st == 12 ? 1 : 3); l++) if (certain(m, N, B, l)) { out.push_back({(u8*)at, (int)w, l}); break; } } } };
    auto fetch = [&](const u8* from, u8* to, size_t len) { for (size_t i = 0; i < len; i += 64) for (int k = 0; k < 64; k += 16) _mm_store_si128((__m128i*)(to + i + k), _mm_stream_load_si128((__m128i*)(from + i + k))); };
    // Once the layout is known only a few places have to be looked at.
    if (!phases.empty()) { const u8* a = (const u8*)(((size_t)p + 255) & ~(size_t)255); size_t big = 0; for (auto& k : keys) big = std::max(big, sims[k.sim]->rig.batches[k.batch].slot.size() * matrixStride(foundLayout) * 4);
        std::set<size_t> ends{MARK * matrixStride(foundLayout) * 4};      // where the mark of a corrected list would be
        for (const u8* c = a; c + 256 <= q + n; c += 256) for (u32 ph : phases) { const u8* at = c + ph; if (at + 48 > q + n) continue; alignas(16) float h[12]; for (int k = 0; k < 3; k++) _mm_store_si128((__m128i*)(h + 4 * k), _mm_stream_load_si128((__m128i*)(at + 16 * k)));
            float x = h[0] * h[0] + h[1] * h[1] + h[2] * h[2]; if (!(x > .25f && x < 4)) continue; float y = h[4] * h[4] + h[5] * h[5] + h[6] * h[6], z = h[0] * h[4] + h[1] * h[5] + h[2] * h[6]; if (!(std::fabs(x - y) < .02f * x && std::fabs(z) < .02f * x)) continue;
            bool old = false; for (size_t e : ends) if (!old && at + e + 48 <= q + n) { alignas(16) float t[12]; for (int k = 0; k < 3; k++) _mm_store_si128((__m128i*)(t + 4 * k), _mm_stream_load_si128((__m128i*)(at + e + 16 * k))); old = !memcmp(t, STAMP, sizeof STAMP); } if (old) { out.push_back({(u8*)at, 0, -1}); continue; }
            const u8* line = (const u8*)((size_t)at & ~(size_t)63); size_t skip = at - line, len = std::min<size_t>((skip + big + 63) & ~(size_t)63, q + n - line) & ~(size_t)63; if (len <= skip) continue; fetch(line, buf, len); test((const float*)(buf + skip), (len - skip) / 4, at, foundLayout); }
        return; }
    for (u64 o = 0; o < n; o += CH) { size_t len = (size_t)std::min<u64>(CH + OVERLAP, n - o) & ~(size_t)63; for (size_t i = 0; i < len; i += 64) for (int k = 0; k < 64; k += 16) _mm_store_si128((__m128i*)(buf + i + k), _mm_stream_load_si128((__m128i*)(q + o + i + k)));
        const float* f = (const float*)buf; size_t N = len / 4; for (size_t i = 0; i + 12 <= N && i * 4 < CH; i += 4) test(f + i, N - i, q + o + i * 4, -1); }
}
// Reading memory meant for the graphics card is slow, so a few helpers share the work.
class Helpers {
    std::mutex m; std::condition_variable go, done; const std::function<void(int)>* job = nullptr; int next = 0, count = 0, busy = 0; bool started = false;
    void run(std::unique_lock<std::mutex>& l) { while (job && next < count) { int i = next++; busy++; auto f = job; l.unlock(); try { (*f)(i); } catch (...) {} l.lock(); if (!--busy && next >= count) done.notify_all(); } }
public:
    void share(int n, const std::function<void(int)>& f) { std::unique_lock<std::mutex> l(m); if (!started) { started = true; int k = (int)std::min(5u, std::max(2u, std::thread::hardware_concurrency()) - 1); for (int i = 0; i < k; i++) std::thread([this] { std::unique_lock<std::mutex> l(m); for (;;) { go.wait(l, [this] { return job && next < count; }); run(l); } }).detach(); }
        job = &f; next = 0; count = n; go.notify_all(); run(l); done.wait(l, [this] { return !busy && next >= count; }); job = nullptr; }
};
static Helpers& helpers() { static Helpers* h = new Helpers; return *h; }

// If nothing works: everything needed to see how this game hands bones to the graphics card.
template <class C> static void diagnose(const Part& p, const std::vector<Range>& data, C cpu) {
    Bytes o; auto put = [&](const char* t, const void* d, size_t n) { char h[16] = {}; strncpy(h, t, 11); u32 z = (u32)n; memcpy(h + 12, &z, 4); o.insert(o.end(), h, h + 16); o.insert(o.end(), (const u8*)d, (const u8*)d + n); };
    auto& b = sims[p.sim]->rig.batches[p.batch]; put("slots", b.slot.data(), b.slot.size() * 4); put("args", p.arg, sizeof p.arg); { std::lock_guard<std::mutex> l(codeMx); for (auto k : {std::make_pair("vertex", p.pso), std::make_pair("rootsig", p.sig)}) { auto i = codeOf.find(k.second); if (i != codeOf.end() && i->second) put(k.first, i->second->data(), i->second->size()); } }
    put("heap", &p.heap, sizeof p.heap); for (int i = 0; i < 32; i++) if (p.arg[i].kind == 2) { std::vector<View12> t; auto L = layoutOf(p.sig); for (u32 e = 0; e < 256; e++) { Range r; t.push_back(rangeAt(p, L.get(), i, e, r) ? View12{r.va, r.size} : View12{}); } put("table", &i, 4); put("views", t.data(), t.size() * sizeof(View12)); }
    for (auto& r : data) { u64 room = 0; u8* q = cpu(r, room); u64 t[4] = {(u64)r.arg, r.entry, r.size, q ? room : 0}; put("range", t, sizeof t); if (q && o.size() < (6 << 20)) put("data", q, (size_t)std::min<u64>(room, 65536)); }
    std::vector<u64> m; for (auto& x : mem) { m.push_back(x.first); m.push_back(x.second.size); } put("memory", m.data(), m.size() * 8); saveDiagnostic(o);
}
static u64 poseOf(const Found& x) { auto& b = sims[x.sim]->rig.batches[x.batch]; size_t st = matrixStride(x.layout); u64 h = 1 + x.layout; for (int m : b.mark) if (m >= 0) h = fnv(&x.m[st * m], st * 4, h); return h ? h : 1; }      // which pose a list belongs to, by its markers
static void submit(ID3D12CommandList* const* cl, UINT n) {
    std::vector<ListState*> ls; bool any = false; { std::shared_lock<std::shared_mutex> l(listMx); for (UINT i = 0; i < n; i++) { auto k = lists.find(cl[i]); if (k == lists.end()) continue; ls.push_back(k->second.get()); any |= !k->second->parts.empty(); } }
    static std::mutex cMx; static std::map<VA, Copy> recent; { std::lock_guard<std::mutex> l(cMx); for (auto s : ls) { for (auto& c : s->copies) recent[c.to] = c; s->copies.clear(); } if (recent.size() > 60000) recent.clear(); }
    if (!any) return; std::lock_guard<std::mutex> lr(rigMx); std::shared_lock<std::shared_mutex> lm(memMx);
    u32 f = frames; LONGLONG now = ticks(); if (f != lastFrame || (!f && seconds(now - lastTime) > .006)) { lastFrame = f; lastTime = now; frameNo++; }
    if (!wrote.empty() && wrote[0].frame != frameNo) { std::vector<float> is; for (auto& w : wrote) { bool there = false; for (auto& m : mem) there |= w.at >= m.second.cpu && w.at + w.m.size() * 4 <= m.second.cpu + m.second.size; if (!there) continue; is.resize(w.m.size()); pull(is.data(), w.at, is.size() * 4); if (memcmp(&is[w.mark], STAMP, sizeof STAMP)) continue; nChecked++; if (memcmp(is.data(), w.m.data(), is.size() * 4)) nBroken++; } wrote.clear(); }
    auto cpu = [&](const Range& r, u64& room) -> u8* { u8* p = reach(r.va, room); if (!p) { std::lock_guard<std::mutex> l(cMx); auto i = recent.upper_bound(r.va); if (i != recent.begin()) { --i; u64 o = r.va - i->first; if (o < i->second.size && (p = reach(i->second.from + o, room))) room = std::min(room, i->second.size - o); } } if (p && r.size) room = std::min(room, r.size); return p; };
    std::vector<Found> found; std::unordered_set<const u8*> taken; std::vector<Part> open, doubtful, astray; const u8* leftover = nullptr; std::vector<std::pair<Part, const u8*>> old; std::set<std::pair<int, int>> drawnNow; bool any2 = false, shared = false; int done = 0; std::vector<Part> twice;
    auto take = [&](u8* p, int layout, int sim, int batch) { auto& b = sims[sim]->rig.batches[batch]; size_t w = matrixStride(layout) * b.slot.size(); if (taken.count(p)) { shared = true; return 1; } Found x{p, layout, sim, batch, {}}; x.m.resize(w); pull(x.m.data(), p, w * 4); if (stamped(x.m.data(), b, layout)) { leftover = p; done++; return 1; } if (!isPalette(x.m.data(), w, b, {0, layout})) return 0; taken.insert(p); found.push_back(std::move(x)); return 2; };      // 1: corrected before. That may be a leftover, so it does not prove that this is the list in use
    // Once the shaders lead to the lists, nothing is searched for any more. A search also finds lists the game is still writing, on another
    // thread, for calls to come: corrected and marked as such, they would end up half the avatar's and half the original's.
    const bool direct = nExact > 500;
    for (auto s : ls) { for (auto& part : s->parts) { if ((size_t)part.sim >= sims.size()) continue; auto& b = sims[part.sim]->rig.batches[part.batch]; drawnNow.insert({part.sim, part.batch}); size_t k = b.slot.size(); bool hit = false; Range r;
            auto L = layoutOf(part.sig); auto own = exact(part, L.get()); const size_t need = 48 * k; bool sure = own && trusted.count(part.pso);
            // Every list in this buffer that is this part's: a shader may read last frame's bones as well. Once it is clear where in
            // a buffer the lists begin, no other place counts.
            auto look = [&](const Range& r, const char* how) { if (r.size && r.size < need) return 0; u64 room; u8* p = cpu(r, room); if (!p || room < need) return 0; int got = 0; const bool fixed = !shapes.empty() && shapes[0].hits >= 20;
                for (size_t i = 0; i < (fixed ? 1 : shapes.size()); i++) { auto& z = shapes[i]; if (z.at * 4 + matrixStride(z.layout) * k * 4 <= room) if (int g = take(p + z.at * 4, z.layout, part.sim, part.batch)) z.hits++, got = std::max(got, g); } if (got || fixed) return got;
                size_t len = (size_t)std::min<u64>(room, r.size ? 65536 : 16384) / 4; std::vector<float> copy(len); pull(copy.data(), p, len * 4); Palette q;
                for (size_t from = 0; findPalette(copy.data(), len, b, from, q); from = q.at + matrixStride(q.layout) * k) { bool known = false; for (auto& z : shapes) known |= z.at == q.at && z.layout == q.layout; if (!known && shapes.size() < 12) { shapes.push_back({q.at, q.layout, 1}); if (shapes.size() == 1) sayRunning("Direct3D 12", q.layout); logf("physics: bone matrices %s, argument %d/%u, offset %zu, buffer of %llu", how, r.arg, r.entry, q.at * 4, (unsigned long long)r.size); } got = std::max(got, take(p + q.at * 4, q.layout, part.sim, part.batch)); if (!r.size) break; } return got; };
            leftover = nullptr; shared = false; bool weak = false, fresh = false; auto sureOf = [&](int got) { weak |= got == 1; return got == 2; };
            // Tables as they were at the call come first. If they lead to a fresh list, the table as it is now is left alone: it may have
            // been filled anew for a later call, whose list could still be in the making.
            { int best = 0; for (auto& e : part.seen) { bool mine = !own; if (own) for (auto& o : *own) mine |= o.first == e.arg && o.second == e.entry; if (mine) best = std::max(best, look({e.v.va, e.v.size, e.arg, e.entry}, "in the table as it was at the call")); } fresh = best == 2 || (best == 1 && !leftover);
              if (own) { hit = best > 0; if (best < 2) for (auto& e : *own) if (rangeAt(part, L.get(), e.first, e.second, r)) { const u8* before = leftover; leftover = nullptr; int g = look(r, "where the shader reads them"); hit |= g > 0; fresh |= g == 2 || (g == 1 && !leftover); if (!leftover) leftover = before; } if (hit && !fresh && leftover) old.push_back({part, leftover}); else if (hit && shared && best < 2) { nShared++; twice.push_back(part); } if (hit) { nExact++; if (!sure) trusted.insert(part.pso); } } else if (sureOf(best)) { hit = true; nEarlier++; } }
            Learnt* T = own ? nullptr : &learnt[part.pso]; if (T && !hit) { T->draws++; if (T->draws > 16) for (auto& e : T->hits) if (e.second * 10 >= T->draws * 9 && rangeAt(part, L.get(), e.first.first, e.first.second, r) && sureOf(look(r, "at the usual entry"))) { e.second++; hit = true; } nLearnt += hit; }
            if (!hit && sure) nOther++;
            // The shader is not known: every list of this part among the data at hand. Leftovers do no harm, a list left out would.
            if (!hit && !sure && !direct && now >= quietUntil && seconds(ticks() - now) < .008) { searches++; std::vector<Range> data = rangesOf(part, 1024); for (int past = 0; past < 2 && !hit && !(past && bounds); past++) for (auto& r : data) if (beyond(part, r.arg, r.entry) == !!past && sureOf(look(r, "among the data at hand"))) { hit = true; if (T) T->hits[{r.arg, r.entry}]++; if (!past) bounds = true; } nTried += hit;
                if (!hit && shapes.empty() && searches % 200 == 0) { quietUntil = now + (LONGLONG)(1 / seconds(1)); static int told = 0; if (told++ < 3) { std::string t; char x[96]; for (int i = 0; i < 32; i++) if (part.arg[i].kind) { snprintf(x, sizeof x, " %d=%s", i, part.arg[i].kind == 1 ? "constants" : part.arg[i].kind == 2 ? "table" : part.arg[i].kind == 3 ? "buffer" : "values"); t += x; if (part.arg[i].kind == 2) { snprintf(x, sizeof x, "@%lld", part.heap.count ? (long long)(part.arg[i].v - part.heap.gpu) / (long long)viewStep : -1ll); t += x; } } snprintf(x, sizeof x, "; heap of %u; views %llu, copied %llu, blank %llu; data:", part.heap.count, (unsigned long long)nViews, (unsigned long long)nCopied, (unsigned long long)nBlank); t += x; for (auto& r : data) { u64 room = 0; bool c = cpu(r, room); snprintf(x, sizeof x, " %d/%u:%llu%s", r.arg, r.entry, (unsigned long long)r.size, c ? "" : "(gpu only)"); if (t.size() < 1500) t += x; } logf("physics: no bone matrices bound directly for a part with %zu bones; arguments:%s", k, t.c_str()); if (told == 1) diagnose(part, data, cpu); } } }
            nDirect += hit;
            if (hit) { auto& B = b; if (part.size == B.count[0]) { if (++listHits > 1000 && !stripHits) listsWork = true; } else if (++stripHits) listsWork = false; nPatched++; any2 = true; } else if (weak) { nPatched++; nWeak++; any2 = true; if (!direct) doubtful.push_back(part); } else if (!direct) open.push_back(part); else { nMissed++; nUnknown += !own; if (own && part.size == b.count[0] && part.size % (TAGS * 3)) { nLost++; lostNow.insert(part.batch); astray.push_back(part); std::string t; char y[40]; for (auto& e : *own) { u64 z = rangeAt(part, L.get(), e.first, e.second, r) ? r.size : 0; snprintf(y, sizeof y, " %u:%llu", e.second, (unsigned long long)z); t += y; } if (lostHow.size() < 200 || lostHow.count(t)) { auto& q = lostHow[t]; q.first++; q.second.insert(part.batch); } } } }
        s->parts.clear(); }
    // A list corrected for an earlier pose cannot be what this draw uses now: the place it was looked for is out of date.
    auto poseNow = [&](int sim) { u64 k = 0; for (auto& x : found) if (x.sim == sim) k = poseOf(x); return k ? k : sims[sim]->stepKey; };
    static u32 sweepUntil = 0; bool certainly = false, sweep = false; if (direct) { for (auto& o : old) { auto i = poseAt.find(o.second); u64 k = poseNow(o.first.sim); if (k && (i == poseAt.end() || i->second.first != k || i->second.second + 1 < frameNo)) { nOld++; open.push_back(o.first); } } certainly = !open.empty(); std::set<int> alive; for (auto& x : found) alive.insert(x.sim); if (!certainly) { for (auto& p : astray) if (alive.count(p.sim)) open.push_back(p); for (auto& p : twice) open.push_back(p); }
        // Whatever the reason a list was missed for: now and then every part is looked for, and in every frame once that has found something.
        sweep = !certainly && !alive.empty() && (sweepUntil > frameNo || frameNo % 8 == 0); if (sweep) { nSweeps++; for (int q : alive) for (size_t k = 0; k < sims[q]->rig.batches.size(); k++) { Part p{}; p.sim = q; p.batch = (int)k; open.push_back(p); } } if (!lostNow.empty()) { nLostIn++; nLostParts += lostNow.size(); lostNow.clear(); } }
    // Parts whose list was not among their data, although others of the same pose were: look right around those, only for that pose.
    static u32 fruitless[2] = {}, turn = 0; const int kind = direct ? !certainly : open.empty(); if (kind && !direct) std::swap(open, doubtful); else open.insert(open.end(), doubtful.begin(), doubtful.end()); const size_t missing = kind ? 0 : open.size() - doubtful.size(); static double spent = 0; static u32 spentIn = 0; if (spentIn != frameNo) { spentIn = frameNo; spent = 0; }
    static std::set<std::pair<int, u64>> poses; static std::map<VA, std::pair<u64, u64>> where; static std::set<u32> phase; static u32 posesIn = 0; if (posesIn != frameNo) { posesIn = frameNo; poses.clear(); } if (!found.empty()) where.clear();      // this frame's poses, and where the latest lists were
    for (auto& x : found) { foundLayout = x.layout; poses.insert({x.sim, poseOf(x)}); for (auto& m : mem) if (x.at >= m.second.cpu && x.at < m.second.cpu + m.second.size) { u64 o = x.at - m.second.cpu; auto w = where.insert({m.first, {o, o}}).first; w->second.first = std::min(w->second.first, o); w->second.second = std::max(w->second.second, o); } if (phase.size() < 5) phase.insert((u32)((size_t)x.at & 255)); }
    if (!open.empty() && !poses.empty() && spent < (certainly ? .005 : .0015) && (sweep || fruitless[kind] < 60 || ++turn % 8 == 0)) { LONGLONG t0 = ticks(); std::vector<Key> keys;
        for (auto& p : open) { auto& b = sims[p.sim]->rig.batches[p.batch]; bool dup = b.slot.size() <= MARK; for (auto& k : keys) dup |= k.sim == p.sim && k.batch == p.batch; if (!dup) keys.push_back({p.sim, p.batch, (int)MARK - 1, b.same[MARK - 1]}); }
        std::vector<u32> ph(phase.begin(), phase.end()); size_t had = found.size(); std::vector<Spot> spots; const double limit = certainly ? .005 : .0015;
        auto accept = [&] {for (auto& x : spots) if (x.layout >= 0 && !taken.count(x.at)) { size_t n = found.size(); if (take(x.at, x.layout, keys[x.key].sim, keys[x.key].batch) && found.size() > n && !poses.count({found.back().sim, poseOf(found.back())})) { taken.erase(x.at); found.pop_back(); } } spots.clear(); };
        // First between the lists of the other parts, where it nearly always is, then further around them.
        if (ph.size() <= 4) for (int around = 0; around < 2; around++) { if (around && (sweep || (certainly && [&] { accept(); std::set<std::pair<int, int>> got; for (size_t i = had; i < found.size(); i++) got.insert({found[i].sim, found[i].batch}); return got.size() >= keys.size(); }()))) break;
            for (auto& w : where) { auto mi = mem.find(w.first); if (mi == mem.end()) continue; auto& m = mi->second; const u64 WIDE = 256 << 10, lo = w.second.first & ~255ull, hi = std::min(m.size, w.second.second + 256); auto go = [&](u64 a, u64 e) { for (; a < e && spent + seconds(ticks() - t0) < limit; a += 65536) scan(m.cpu + a, std::min<u64>(std::min<u64>(65536, e - a) + OVERLAP, m.size - a), keys, spots, ph); };
                if (!around) go(lo > 16384 ? lo - 16384 : 0, std::min(m.size, hi + 16384)); else { go(hi, std::min(m.size, hi + WIDE)); go(lo > WIDE ? lo - WIDE : 0, lo); } } }
        accept();
        // A list that another thread is still writing must be left alone. All lists of a pose hold the very same matrix for the same bone:
        // one that disagrees with those the shaders were led to is not finished yet, or left from another time.
        if (direct && found.size() > had) { for (LONGLONG t1 = ticks(); seconds(ticks() - t1) < 2e-5;) _mm_pause(); std::map<std::tuple<int, u64, int>, const float*> right; for (size_t i = 0; i < had; i++) { auto& x = found[i]; auto& s = *sims[x.sim]; auto& b = s.rig.batches[x.batch]; u64 key = poseOf(x); for (size_t k = 0; k < b.slot.size(); k++) right.insert({std::make_tuple(x.sim, key, s.bodyOf(b.slot[k])), &x.m[k * matrixStride(x.layout)]}); }
            std::vector<size_t> bad; for (size_t i = had; i < found.size(); i++) { auto& x = found[i]; auto& s = *sims[x.sim]; auto& b = s.rig.batches[x.batch]; const size_t st = matrixStride(x.layout); u64 key = poseOf(x); std::vector<float> again(x.m.size()); pull(again.data(), x.at, again.size() * 4); bool ok = !memcmp(again.data(), x.m.data(), again.size() * 4); size_t alone = 0; for (size_t k = 0; ok && k < b.slot.size(); k++) { auto j = right.find(std::make_tuple(x.sim, key, s.bodyOf(b.slot[k]))); if (j == right.end()) alone++; else ok = !memcmp(j->second, &x.m[k * st], st * 4); } if (!ok || (certainly ? alone * 2 > b.slot.size() : alone > 0)) bad.push_back(i); }
            for (size_t i = bad.size(); i-- > 0;) { nUnfinished++; taken.erase(found[bad[i]].at); found.erase(found.begin() + bad[i]); } if (found.size() > had) { sweepUntil = frameNo + 600; if (sweep && !certainly) nSwept += found.size() - had; } }
        nNear += found.size() - had; fruitless[kind] = found.size() > had ? 0 : fruitless[kind] + 1; spent += seconds(ticks() - t0); }
    open.resize(missing); if (direct) open.clear();
    if (!open.empty() && !any2) {
        std::vector<Key> keys; for (auto& p : open) { auto& b = sims[p.sim]->rig.batches[p.batch]; size_t i = MARK - 1; bool dup = b.slot.size() <= MARK; for (auto& k : keys) dup |= k.sim == p.sim && k.batch == p.batch; if (!dup) keys.push_back({p.sim, p.batch, (int)i, b.same[i]}); }
        size_t had = taken.size(); LONGLONG t0 = ticks();
        auto in = [&](VA va, Mapped& m, u64 lo, u64 hi, const std::vector<u32>& ph = {}) { hi = std::min(hi, m.size); if (lo >= hi) return; scanned += hi - lo; const u64 PIECE = 1 << 20; int n = (int)((hi - lo + PIECE - 1) / PIECE); std::vector<std::vector<Spot>> spots(n); const std::function<void(int)> piece = [&](int i) { u64 a = lo + i * PIECE; scan(m.cpu + a, std::min<u64>(PIECE + OVERLAP, hi - a), keys, spots[i], ph); }; if (ph.empty() || n > 8) helpers().share(n, piece); else for (int i = 0; i < n; i++) piece(i);
            for (auto& v : spots) for (auto& x : v) { if (x.layout < 0) { if (taken.insert(x.at).second) done++; } else if (!take(x.at, x.layout, keys[x.key].sim, keys[x.key].batch)) continue; if (x.layout < 0) continue; u64 o = x.at - m.cpu; bool first = homes.empty(); if (homes.size() >= 8 && !homes.count(va)) continue; auto& h = homes[va]; h.phases[(u32)((size_t)x.at & 255)]++; foundLayout = x.layout; Home::Span* sp = nullptr; for (size_t i = h.recent.size(); i-- > 0 && h.recent[i].frame == frameNo;) { auto& r = h.recent[i]; if (o + (1 << 20) >= r.lo && o <= r.hi + (1 << 20)) { sp = &r; break; } }      // finds far apart, such as leftovers, do not count as one stretch
                if (!sp) { h.recent.push_back({frameNo, o, o}); if (h.recent.size() > 200) h.recent.erase(h.recent.begin()); sp = &h.recent.back(); } sp->lo = std::min(sp->lo, o); sp->hi = std::max(sp->hi, o); if (first) { sayRunning("Direct3D 12", x.layout); logf("physics: bone matrices found by searching, %llu bytes into a buffer of %llu", (unsigned long long)(x.at - m.cpu), (unsigned long long)m.size); } } };
        // Where the last couple of seconds had them, the latest places first; never for long, so that the game keeps its speed.
        std::vector<VA> gone; for (auto& h : homes) if (!mem.count(h.first)) gone.push_back(h.first); for (VA v : gone) homes.erase(v);
        std::map<VA, Home> was; for (auto& h : homes) was.insert(h); auto late = [&] { return seconds(ticks() - t0) > .006; };
        for (auto& hh : was) { auto& m = mem.at(hh.first); auto& h = hh.second; std::vector<u32> ph; if (h.phases.size() <= 4 && foundLayout >= 0) for (auto& x : h.phases) ph.push_back(x.first); const u64 M = 128 << 10; std::vector<std::pair<u64, u64>> done; u64 lo = ~0ull, hi = 0;
            auto part = [&](u64 a, u64 b) { a &= ~((1ull << 18) - 1); b = std::min<u64>((b + (1 << 18) - 1) & ~((1ull << 18) - 1), m.size); for (; a < b && !late(); a += 1 << 18) { bool had = false; for (auto& d : done) had |= a >= d.first && std::min<u64>(a + (1 << 18), b) <= d.second; if (!had) in(hh.first, m, a, std::min<u64>(a + (1 << 18), b) + OVERLAP, ph); } }; auto window = [&](u64 a, u64 b) { part(a, b); if (!late()) done.push_back({a & ~((1ull << 18) - 1), std::min<u64>((b + (1 << 18) - 1) & ~((1ull << 18) - 1), m.size)}); };
            for (size_t i = h.recent.size(), k = 0; i-- > 0 && k < 6; k++) { u64 a = h.recent[i].hi, b = a + h.advance * 3 / 2 + (256 << 10); window(a, std::min(b, a + (1 << 20))); if (b > m.size) window(0, b - m.size); window(a, b); }      // what comes next in a rolling buffer
            for (size_t i = h.recent.size(); i-- > 0;) { auto& r = h.recent[i]; lo = std::min(lo, r.lo); hi = std::max(hi, r.hi); if (h.recent.size() - i <= 4) window(r.lo > M ? r.lo - M : 0, r.hi + M); }
            if (hi) window(lo > M ? lo - M : 0, hi + M); }
        // How far a frame moves on, from the last hundred: a single miss must not make the next one likelier.
        for (auto& h : homes) { auto& r = h.second.recent; u64 most = 0; for (size_t i = 1; i < r.size(); i++) if (r[i].lo > r[i - 1].lo && r[i].lo - r[i - 1].lo < (4 << 20)) most = std::max(most, r[i].lo - r[i - 1].lo); h.second.advance = most; }
        searchTime += seconds(ticks() - t0); nSearch++;
        // Nothing new for a while: look everywhere else, a little at a time. (Lists already corrected may be in use again, or just be old.)
        static u32 quiet = 0; quiet = found.empty() ? quiet + 1 : 0;
        if ((taken.size() == had || quiet > 30) && !mem.empty() && now >= scanRest) { auto m = mem.lower_bound(scanAt); if (m == mem.end()) { m = mem.begin(); scanOff = 0; } if (m->first != scanAt) scanOff = 0; const u64 PART = 8 << 20;
            for (LONGLONG t1 = ticks(); seconds(ticks() - t1) < .006;) { in(m->first, m->second, scanOff, scanOff + PART + OVERLAP); scanOff += PART; if (!found.empty()) break; if (scanOff >= m->second.size) { scanOff = 0; if (++m == mem.end()) { m = mem.begin(); if (++sweeps % 6 == 0) { scanRest = now + (LONGLONG)(5 / seconds(1)); scanAt = m->first; static bool told = false; if (!told && homes.empty()) { told = true; logf("physics: searched %llu MB in %zu buffers without finding the bone matrices; saving diagnostic.bin", (unsigned long long)(scanned >> 20), mem.size()); const Part* best = &open[0]; for (auto& p : open) if (sims[p.sim]->rig.batches[p.batch].slot.size() >= sims[best->sim]->rig.batches[best->batch].slot.size()) best = &p; diagnose(*best, rangesOf(*best, 256), cpu); } break; } } } }
            scanAt = m->first; }
        if (taken.size() != had) nPatched += open.size(); else nMissed += open.size();
    } else { nMissed += open.size();
        for (auto& p : open) { static int told = 0; if (told >= 6 || lastFrame < 600) break; auto& B = sims[p.sim]->rig.batches[p.batch]; if (std::max(B.count[0], B.count[1]) < 9000) continue; told++;      // small ones are mostly other things that happen to have as many triangles
            auto L = layoutOf(p.sig); auto own = exact(p, L.get()); if (told == 1) diagnose(p, rangesOf(p, 1024), cpu); std::string t; char x[96]; for (auto& r : rangesOf(p, 1024)) { u64 room = 0; bool c = cpu(r, room); auto v = p.arg[r.arg].kind == 2 ? viewAt(p.heap.cpu + (SIZE_T)((p.arg[r.arg].v - p.heap.gpu) / viewStep + r.entry) * viewStep, false) : nullptr; snprintf(x, sizeof x, " %d/%u:%llu@%d%s", r.arg, r.entry, (unsigned long long)r.size, v ? (int)(v->when - p.when) : 0, c ? "" : "(gpu only)"); if (t.size() < 700) t += x; }
            t += "; at the call:"; for (auto& e : p.seen) { snprintf(x, sizeof x, " %d/%u:%llu", e.arg, e.entry, (unsigned long long)e.v.size); if (t.size() < 1000) t += x; } std::string o; if (own) for (auto& e : *own) { snprintf(x, sizeof x, " %d/%u", e.first, e.second); o += x; } logf("physics: part %d/%d was drawn without correction; layout %s, the shader reads:%s; its data:%s", p.sim, p.batch, L ? "known" : "unknown", own ? o.c_str() : " unknown", t.c_str()); } }
    if (found.empty()) return; direct12 = true;
    // Memory can hold several poses at once: this frame's, one left over, the next one half written. They are told apart by the
    // marker bones every list carries, and each is corrected by itself.
    struct Group { int sim; u64 key; std::vector<size_t> items; bool real = true; }; std::vector<Group> groups;
    for (size_t i = 0; i < found.size(); i++) { auto& x = found[i]; auto& b = sims[x.sim]->rig.batches[x.batch]; size_t st = matrixStride(x.layout); u64 h = poseOf(x);
        Group* g = nullptr; for (auto& y : groups) if (y.sim == x.sim && y.key == h) g = &y; if (!g) { groups.push_back({x.sim, h, {}, true}); g = &groups.back(); } g->items.push_back(i);
        Xf m = readMatrix(&x.m[st * b.same[0]], x.layout); if (dot(m.m.c[0], cross(m.m.c[1], m.m.c[2])) < 0) g->real = false; }      // mirror images do not move time on
    std::vector<Group*> order;
    for (auto& g : groups) { auto& s = *sims[g.sim]; s.use(g.key); for (size_t i : g.items) { auto& x = found[i]; auto& b = s.rig.batches[x.batch]; size_t st = matrixStride(x.layout); for (size_t k = 0; k < b.slot.size(); k++) s.capture(s.bodyOf(b.slot[k]), readMatrix(&x.m[st * k], x.layout)); }
        if (!s.complete()) nWaited += g.items.size();      // bones not seen yet are taken from the pose before
        order.push_back(&g); }
    auto write = [&](Group& g) { auto& s = *sims[g.sim]; for (size_t i : g.items) { auto& x = found[i]; auto& b = s.rig.batches[x.batch]; size_t st = matrixStride(x.layout), n = b.slot.size(); for (size_t k = 0; k < n; k++) writeMatrix(&x.m[st * k], x.layout, s.apply(b.slot[k], readMatrix(&x.m[st * k], x.layout))); if (n > MARK) std::copy(STAMP, STAMP + 12, x.m.begin() + st * MARK); memcpy(x.at, x.m.data(), x.m.size() * 4); nLists++; if (poseAt.size() > 200000) poseAt.clear(); poseAt[x.at] = {g.key, frameNo}; if (frameNo % 4 == 0 && n > MARK && wrote.size() < 400) wrote.push_back({x.at, frameNo, st * MARK, x.m}); } };
    // Time moves on once for each new pose. The game may announce the end of a frame while it is already drawing the next one, and it
    // draws a pose several times (depth, shadows, colours) with a list for each: all of them have to get the very same hair and cloth.
    for (size_t q = 0; q < sims.size(); q++) { auto& s = *sims[q]; Group *lead = nullptr, *same = nullptr; size_t most = 0; for (auto g : order) if ((size_t)g->sim == q) most = std::max(most, g->items.size()); if (!most) continue;
        const double gone = s.stepAt ? seconds(now - s.stepAt) : 1 / 60.; const bool due = s.stepFrame != frameNo || gone > .25 * s.usual();      // a pose that stays exactly as it was means that the game itself stands still
        for (auto g : order) if ((size_t)g->sim == q) { if (s.stepKey && g->key == s.stepKey) same = g; else if (g->real && due && g->items.size() * 2 > most && !s.known(g->key) && (!lead || found[g->items.back()].at > found[lead->items.back()].at)) lead = g; }      // the fullest pose; of equals, the one written last
        if (same) { s.use(same->key); s.advance(0); s.remember(same->key); write(*same); nSame++; nSplit += s.stepFrame != frameNo; }      // only what was not drawn yet
        if (lead) { if (s.stepFrame == frameNo) nEarly++; if (s.usual() > 0 && gone < .1) { wavered += std::fabs(gone - s.usual()); usualSum += s.usual(); } s.begin(); s.away(s.seenAt ? seconds(now - s.seenAt) : 0); s.use(lead->key); s.stepKey = lead->key; s.stepAt = now; s.stepFrame = frameNo; s.advance((float)std::min(gone, 1.)); s.remember(lead->key); saySkeleton(s); write(*lead); nSteps++; }
        for (auto g : order) if ((size_t)g->sim == q && g != lead && g != same) { s.use(g->key); s.settle(); auto old = s.known(g->key); std::vector<Xf> keep; if (old) { keep = s.local; s.local = old->local; } write(*g); if (old) s.local = std::move(keep); else s.remember(g->key); nOtherPose++; }
        s.seenAt = now; }
}
static void hookList(CL* c);
template <int I> static void STDMETHODCALLTYPE dExec(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* l) {
    if (enabled && !inside) { Inside g; try { LONGLONG t0 = ticks(); submit(l, n); workTime += seconds(ticks() - t0); } catch (...) { nFailed++; }
        { for (UINT i = 0; i < n; i++) { CL* c; if (l[i]->GetType() == D3D12_COMMAND_LIST_TYPE_DIRECT && SUCCEEDED(l[i]->QueryInterface(__uuidof(CL), (void**)&c))) { look(c); c->Release(); } } } }
    kExec.orig[I](q, n, l);
}

// ---- Connecting ------------------------------------------------------------------------------------------------------------
static void hookViews(DV* d);
static void hookList(CL* c) {
    DV* d; if (viewStep && SUCCEEDED(c->GetDevice(__uuidof(DV), (void**)&d))) { u32 st = d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); if (st) viewStep = st; hookViews(d); d->Release(); }
    std::lock_guard<std::mutex> l(hookMx); attach(kPso, c, 25, DETOURS(dPso)); attach(kVal, c, 34, DETOURS(dVal)); attach(kVals, c, 36, DETOURS(dVals));
    attach(kReset, c, 10, DETOURS(dReset)); attach(kDrawP, c, 12, DETOURS(dDrawP)); attach(kDrawI, c, 13, DETOURS(dDrawI)); attach(kCopyB, c, 15, DETOURS(dCopyB)); attach(kCopyR, c, 17, DETOURS(dCopyR)); attach(kHeaps, c, 28, DETOURS(dHeaps)); attach(kRootSig, c, 30, DETOURS(dRootSig));
    attach(kTable, c, 32, DETOURS(dTable)); attach(kCbv, c, 38, DETOURS(dCbv)); attach(kSrv, c, 40, DETOURS(dSrv)); attach(kInd, c, 59, DETOURS(dInd));
}
static std::atomic<bool> connected{false};
static void hookViews(DV* d) {
    { std::lock_guard<std::mutex> l(hookMx); attach(kMkCbv, d, 17, DETOURS(dMkCbv)); attach(kMkSrv, d, 18, DETOURS(dMkSrv)); attach(kCopyD, d, 23, DETOURS(dCopyD)); attach(kCopyS, d, 24, DETOURS(dCopyS)); attach(kMkPso, d, 10, DETOURS(dMkPso)); attach(kMkSig, d, 16, DETOURS(dMkSig)); DV* d2; if (SUCCEEDED(d->QueryInterface(DEVICE2, (void**)&d2))) { attach(kMkPsoS, d2, 47, DETOURS(dMkPsoS)); d2->Release(); } }
    static std::atomic<bool> once{false}; ID3D12Device1* d1; if (!once.exchange(true) && SUCCEEDED(d->QueryInterface(__uuidof(ID3D12Device1), (void**)&d1))) { IUnknown *b = nullptr, *b1 = nullptr; if (SUCCEEDED(d1->CreatePipelineLibrary(nullptr, 0, LIBRARY0, (void**)&b)) && b) { std::lock_guard<std::mutex> l(hookMx); attach(kLoad, b, 9, DETOURS(dLoad)); if (SUCCEEDED(b->QueryInterface(LIBRARY1, (void**)&b1)) && b1) { attach(kLoadS, b1, 13, DETOURS(dLoadS)); b1->Release(); } b->Release(); } d1->Release(); }
}
static void hookDevice12(DV* d) {
    if (connected.exchange(true)) return; Inside g;
    hookViews(d);
    viewStep = d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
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
        if (connected && (i < 3 || (nPatched == 0 && i < 40) || (i % 5 == 0 && i < 60))) logf("physics: %llu indexed, %llu plain, %llu indirect draws; avatar parts seen %llu, corrected %llu, missed %llu; bone lists corrected %llu, partial %llu; %.1f ms per search, %llu searches, %llu direct (%llu exact, %llu learnt, %llu as at the call, %llu tried), %llu nearby, %llu in doubt, %llu other objects; poses %llu, %llu again (%llu after the frame ended), %llu before the frame ended, %llu others; looked at again %llu, broken %llu; out of date %llu, unfinished %llu, shared %llu, sweeps %llu found %llu; lost %llu in %llu goes of %.1f parts; failures %llu, unknown shaders %llu, chance sizes %llu; kinds of draw functions %d; time wavers by %.0f%%; pipelines %u, read %u, from a library %u; %.2f ms per frame; frames %u; largest part drawn %u; avatar part sizes:%s", (unsigned long long)nIndexed, (unsigned long long)nPlain, (unsigned long long)nIndirect, (unsigned long long)nOurs, (unsigned long long)nPatched, (unsigned long long)nMissed, (unsigned long long)nLists, (unsigned long long)nWaited, nSearch ? searchTime * 1000 / nSearch : 0., (unsigned long long)nSearch, (unsigned long long)nDirect, (unsigned long long)nExact, (unsigned long long)nLearnt, (unsigned long long)nEarlier, (unsigned long long)nTried, (unsigned long long)nNear, (unsigned long long)nWeak, (unsigned long long)nOther, (unsigned long long)nSteps, (unsigned long long)nSame, (unsigned long long)nSplit, (unsigned long long)nEarly, (unsigned long long)nOtherPose, (unsigned long long)nChecked, (unsigned long long)nBroken, (unsigned long long)nOld, (unsigned long long)nUnfinished, (unsigned long long)nShared, (unsigned long long)nSweeps, (unsigned long long)nSwept, (unsigned long long)nLost, (unsigned long long)nLostIn, nLostIn ? (double)nLostParts / nLostIn : 0., (unsigned long long)nFailed, (unsigned long long)nUnknown, (unsigned long long)nStrips, [] { std::lock_guard<std::mutex> l(hookMx); int k = 0; for (auto a : kDrawI.at) k += !!a; return k; }(), usualSum > 0 ? 100 * wavered / usualSum : 0., (unsigned)nPso, (unsigned)nPsoRead, (unsigned)nPsoLib, frameNo ? workTime * 1000 / frameNo : 0., (unsigned)frames, (unsigned)biggest, t.c_str()); { std::lock_guard<std::mutex> l(rigMx); std::vector<std::pair<u64, std::string>> v; for (auto& h : lostHow) v.push_back({h.second.first, h.first}); std::sort(v.rbegin(), v.rend()); for (size_t k = 0; k < v.size() && k < 6; k++) { std::string q; int c = 0; for (int b : lostHow[v[k].second].second) if (c++ < 50) q += " " + std::to_string(b); logf("physics: lost %llu times with buffers%s: parts%s", (unsigned long long)v[k].first, v[k].second.c_str(), q.c_str()); } } }
    return 0;
}
void install12() { hookModule(); if (HANDLE t = CreateThread(nullptr, 0, watch, nullptr, 0, nullptr)) CloseHandle(t); }
