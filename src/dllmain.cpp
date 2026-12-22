// Loaded by the game as dinput8.dll (or as an .asi). Redirects the player character's model files to
// converted copies kept in VRoidAvatar\cache. No game file is ever modified.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cstdarg>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include "../third_party/minhook/include/MinHook.h"
#include "convert.h"
#include "render.h"
namespace fs = std::filesystem;
static const char* VERSION = "1.1";
static HMODULE self; static fs::path base; static std::mutex logMx, buildMx; static std::once_flag initOnce; static thread_local int busy = 0;
struct Busy { Busy() { busy++; } ~Busy() { busy--; } };

void logf(const char* f, ...) { char b[1024]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); std::lock_guard<std::mutex> l(logMx); Busy g; std::ofstream(base / "log.txt", std::ios::app) << b << "\n"; }
static Bytes readFile(const fs::path& p) { std::ifstream f(p, std::ios::binary); if (!f) fail("cannot read a required file"); f.seekg(0, std::ios::end); Bytes b((size_t)f.tellg()); f.seekg(0); f.read((char*)b.data(), b.size()); if (!f) fail("cannot read a required file"); return b; }
static void writeFile(const fs::path& p, const Bytes& b) { fs::create_directories(p.parent_path()); fs::path t = p; t += L".tmp"; { std::ofstream f(t, std::ios::binary); f.write((const char*)b.data(), b.size()); if (!f) fail("cannot write to the VRoidAvatar\\cache folder (disk full or read-only?)"); } fs::rename(t, p); }
static std::string utf8(const std::wstring& w) { int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), 0, 0, 0, 0); std::string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, 0, 0); return s; }
static std::string hex(u64 v) { char b[20]; snprintf(b, sizeof b, "%016llx", (unsigned long long)v); return b; }
static u64 stampOf(const fs::path& p, u64 h) { auto n = p.wstring(); for (auto& c : n) { if (c == '/') c = '\\'; else if (c >= 'A' && c <= 'Z') c += 32; } u64 a[2] = {(u64)fs::file_size(p), (u64)fs::last_write_time(p).time_since_epoch().count()}; return fnv(a, 16, fnv(n.data(), n.size() * 2, h)); }

static bool ready = false, ownProportions = true; static std::unique_ptr<Prepared> P; static fs::path avatarFile, cacheDir; static std::wstring notice; static Options opt; static PhysicsOptions phys; static bool physics = true; static float measured = 0;
static bool isPlayer(const std::wstring& folder) { return folder.size() >= 10 && folder[0] == 'c' && folder[1] == '_' && folder.compare(4, 6, L"_kiryu") == 0 && (folder.size() == 10 || folder[10] == '_'); }

static void setup() {
    Busy g; wchar_t buf[MAX_PATH * 4]; GetModuleFileNameW(nullptr, buf, MAX_PATH * 4); fs::path exe = buf; GetModuleFileNameW(self, buf, MAX_PATH * 4); fs::path dll = buf;
    std::error_code ec; base = exe.parent_path() / L"VRoidAvatar"; if (!fs::is_directory(base, ec) && fs::is_directory(dll.parent_path() / L"VRoidAvatar", ec)) base = dll.parent_path() / L"VRoidAvatar";
    fs::create_directories(base, ec); fs::remove(base / "log.txt", ec);
    logf("VRoid Avatar mod %s, game: %s", VERSION, utf8(exe.filename().wstring()).c_str());
    try {
        std::ifstream ini(base / "settings.ini"); std::string line; while (std::getline(ini, line)) { auto e = line.find('='); if (e == std::string::npos || line[0] == ';') continue; std::string k = lower(line.substr(0, e)); k.erase(k.find_last_not_of(" \t") + 1); double v = atof(line.c_str() + e + 1);
            if (k == "texturesize" && (v == 1024 || v == 2048 || v == 4096)) opt.texSize = (int)v; if (k == "heightadjust" && v >= .5 && v <= 1.5) opt.heightAdjust = (float)v; if (k == "ownproportions") ownProportions = v != 0; if (k == "physics") physics = v != 0; if (k == "physicsstrength" && v >= .1 && v <= 5) phys.strength = (float)v; if (k == "physicsmovement" && v >= 0 && v <= 1) phys.movement = (float)v; }
        if (physics) setRenderOptions(phys); else { removeRenderHooks(); logf("physics: switched off in settings.ini"); }
        fs::file_time_type newest{}; for (auto& f : fs::directory_iterator(base)) if (f.is_regular_file() && lower(utf8(f.path().extension().wstring())) == ".vrm" && (avatarFile.empty() || f.last_write_time() > newest)) { avatarFile = f.path(); newest = f.last_write_time(); }
        if (avatarFile.empty()) { notice = L"No avatar found yet.\n\nExport your character from VRoid Studio as a .vrm file and put it in this folder:\n\n" + base.wstring() + L"\n\nThen start the game again. For now, the game will run normally."; logf("no .vrm file found"); return; }
        logf("avatar file: %s", utf8(avatarFile.filename().wstring()).c_str());
        // Target height: measured from the player's standard game model.
        fs::path data; for (auto d : {exe.parent_path() / "data", exe.parent_path() / "media" / "data", exe.parent_path().parent_path() / "data", exe.parent_path().parent_path() / "media" / "data"}) if (fs::is_directory(d / "chara", ec)) { data = d; break; }
        u64 key = stampOf(avatarFile, fnv(VERSION, strlen(VERSION))); key = fnv(&opt, sizeof opt, key); key = fnv(&ownProportions, 1, key);
        if (!data.empty()) { for (auto sub : {"chara/w64/adv/c_cm_kiryu", "chara/w64/auth/c_cm_kiryu", "chara/w64/auth/c_am_kiryu", "chara/w64/auth/c_at_kiryu"}) { fs::path m = data / sub / "mesh.par"; if (measured > 0 || !fs::is_regular_file(m, ec)) continue; try { Par p(readFile(m)); for (size_t i = 0; i < p.files.size(); i++) if (endsWith(lower(p.files[i].name), ".gmd")) measured = std::max(measured, gmdHeight(p.read(i))); } catch (std::exception& e) { logf("height check: %s", e.what()); } } }
        else logf("game data folder not found next to the game program");
        if (measured < 1.6f || measured > 2.1f) { logf("using the standard height of 1.84 m (measured %.3f)", measured); measured = 1.84f; } else logf("target height %.3f m", measured);
        key = fnv(&measured, 4, key); cacheDir = base / "cache" / hex(key);
        if (fs::is_directory(base / "cache", ec)) for (auto& d : fs::directory_iterator(base / "cache")) { auto n = utf8(d.path().filename().wstring()); if (d.is_directory() && n.size() == 16 && n.find_first_not_of("0123456789abcdef") == std::string::npos && d.path() != cacheDir) fs::remove_all(d.path(), ec); }
        ready = true;
    } catch (std::exception& e) { logf("ERROR: %s", e.what()); notice = L"The avatar could not be prepared, so the game will run normally.\n\nSee log.txt in the VRoidAvatar folder."; }
}
static Prepared& prepared() { if (!P) { DWORD t = GetTickCount(); P = std::make_unique<Prepared>(prepareAvatar(readFile(avatarFile), opt)); P->targetHeight = measured; logf("avatar prepared in %lu ms", GetTickCount() - t); } return *P; }

// The game names the player's skeleton with a fixed string in its program data. Pointing that string (in memory only)
// at an extra skeleton gives the player the avatar's proportions while every other character keeps the original.
static const char OLD_SKEL[] = "c_cm_bone", NEW_SKEL[] = "c_cm_bonv";
static int switchSkeleton() {
    auto m = (u8*)GetModuleHandleW(nullptr); auto nt = (IMAGE_NT_HEADERS*)(m + ((IMAGE_DOS_HEADER*)m)->e_lfanew); auto s = IMAGE_FIRST_SECTION(nt); int hits = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) { if ((s[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) || !(s[i].Characteristics & IMAGE_SCN_CNT_INITIALIZED_DATA)) continue;
        u8 *a = m + s[i].VirtualAddress, *e = a + s[i].Misc.VirtualSize; MEMORY_BASIC_INFORMATION mi;
        while (a < e && VirtualQuery(a, &mi, sizeof mi)) { u8* end = std::min(e, (u8*)mi.BaseAddress + mi.RegionSize);
            if (mi.State == MEM_COMMIT && !(mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) for (u8* p = a + 1; p + 10 <= end; p++) if (!p[-1] && !memcmp(p, OLD_SKEL, 9) && (!p[9] || p[9] == '.')) { DWORD o; if (VirtualProtect(p, 9, PAGE_READWRITE, &o)) { memcpy(p, NEW_SKEL, 9); VirtualProtect(p, 9, o, &o); hits++; } }
            a = end; } }
    return hits;
}

static std::set<std::wstring> failed; static bool skeletonDone = false;
static std::wstring redirect(const wchar_t* name) {
    if (busy || !name || !*name) return L"";
    std::wstring s = name; for (auto& c : s) { if (c == '\\') c = '/'; else if (c >= 'A' && c <= 'Z') c += 32; }
    if (s.size() < 8 || s.compare(s.size() - 4, 4, L".par")) return L"";
    size_t slash = s.rfind('/'); if (slash == std::wstring::npos || !slash) return L"";
    std::wstring leaf = s.substr(slash + 1); size_t prev = s.rfind('/', slash - 1); std::wstring folder = s.substr(prev == std::wstring::npos ? 0 : prev + 1, slash - (prev == std::wstring::npos ? 0 : prev + 1));
    bool skel = folder == L"chara_common" && leaf == L"bone.par", chr = isPlayer(folder) && s.find(L"chara/") != std::wstring::npos;
    if (!skel && !chr) return L"";
    std::call_once(initOnce, setup); if (!ready || (skel && !ownProportions)) return L"";
    Busy g; std::lock_guard<std::mutex> l(buildMx); wchar_t full[2048]; DWORD n = GetFullPathNameW(name, 2048, full, nullptr); if (!n || n >= 2048) return L"";
    fs::path src = full, dir = src.parent_path(); std::error_code ec; if (!fs::is_regular_file(src, ec)) return L"";
    std::wstring id = skel ? src.wstring() : dir.wstring(); if (failed.count(id)) return L"";
    try {
        if (skel) {
            fs::path out = cacheDir / hex(stampOf(src, 7)) / leaf;
            if (!fs::exists(out)) { Par p(readFile(src)); int i = p.find("c_cm_bone.gmd"); if (i < 0) fail("standard skeleton not found"); p.add("c_cm_bonv.gmd", convertSkeleton(p.read(i), prepared(), NEW_SKEL), i); writeFile(out, p.write()); }
            if (!skeletonDone) { skeletonDone = true; int h = switchSkeleton(); logf(h ? "player skeleton: avatar proportions active (%d)" : "player skeleton: name not found in the game program, standard skeleton stays in use (%d)", h); }
            return out.wstring();
        }
        std::vector<fs::path> files; for (auto& f : fs::directory_iterator(dir)) if (f.is_regular_file() && lower(utf8(f.path().extension().wstring())) == ".par") files.push_back(f.path());
        std::sort(files.begin(), files.end()); u64 k = 11; for (auto& f : files) k = stampOf(f, k); fs::path out = cacheDir / hex(k);
        if (!fs::exists(out / "done")) {
            DWORD t = GetTickCount(); logf("converting %s", utf8(dir.wstring()).c_str()); std::vector<std::unique_ptr<Par>> own; std::vector<Par*> ps; std::vector<fs::path> names;
            for (auto& f : files) { Bytes b = readFile(f); if (!Par::looksLikePar(b)) continue; own.push_back(std::make_unique<Par>(std::move(b))); ps.push_back(own.back().get()); names.push_back(f.filename()); }
            Bytes rigs; for (int i : convertCharacter(ps, prepared(), rigs)) writeFile(out / lower(utf8(names[i].wstring())), ps[i]->write());
            writeFile(out / "done", rigs); logf("done in %lu ms", GetTickCount() - t);
        }
        if (physics) try { Bytes rigs = readFile(out / "done"); if (!rigs.empty()) addRigs(rigs); } catch (std::exception& e) { logf("physics: %s", e.what()); }
        out /= leaf; return fs::exists(out) ? out.wstring() : L"";
    } catch (std::exception& e) { failed.insert(id); logf("ERROR: %s (original file will be used): %s", utf8(id).c_str(), e.what()); return L""; }
}

static decltype(&CreateFileW) oCreateW; static decltype(&CreateFileA) oCreateA; static decltype(&CreateFile2) oCreate2; static decltype(&GetFileAttributesExW) oAttrW; static decltype(&GetFileAttributesExA) oAttrA; static decltype(&FindFirstFileExW) oFindW;
static std::wstring wide(const char* a) { if (!a) return L""; UINT cp = AreFileApisANSI() ? CP_ACP : CP_OEMCP; int n = MultiByteToWideChar(cp, 0, a, -1, 0, 0); std::wstring w(n > 0 ? n : 1, 0); MultiByteToWideChar(cp, 0, a, -1, &w[0], n); w.resize(w.size() - 1); return w; }
struct KeepError { DWORD e = GetLastError(); void restore() { SetLastError(e); } };
static std::wstring safe(const wchar_t* n) { KeepError k; std::wstring r; try { r = redirect(n); } catch (...) {} k.restore(); return r; }
static bool mayMatch(const char* a) { if (busy || !a) return false; size_t n = strlen(a); return n > 4 && !_stricmp(a + n - 4, ".par"); }
static bool reading(DWORD acc, DWORD disp) { return !(acc & (GENERIC_WRITE | FILE_WRITE_DATA)) && disp == OPEN_EXISTING; }
static HANDLE WINAPI hCreateW(LPCWSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) { std::wstring r = reading(a, d) ? safe(n) : L""; return oCreateW(r.empty() ? n : r.c_str(), a, s, sa, d, f, t); }
static HANDLE WINAPI hCreateA(LPCSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) { if (reading(a, d) && mayMatch(n)) { auto r = safe(wide(n).c_str()); if (!r.empty()) return oCreateW(r.c_str(), a, s, sa, d, f, t); } return oCreateA(n, a, s, sa, d, f, t); }
static HANDLE WINAPI hCreate2(LPCWSTR n, DWORD a, DWORD s, DWORD d, LPCREATEFILE2_EXTENDED_PARAMETERS x) { std::wstring r = reading(a, d) ? safe(n) : L""; return oCreate2(r.empty() ? n : r.c_str(), a, s, d, x); }
static BOOL WINAPI hAttrW(LPCWSTR n, GET_FILEEX_INFO_LEVELS l, LPVOID i) { auto r = safe(n); return oAttrW(r.empty() ? n : r.c_str(), l, i); }
static BOOL WINAPI hAttrA(LPCSTR n, GET_FILEEX_INFO_LEVELS l, LPVOID i) { if (mayMatch(n)) { auto r = safe(wide(n).c_str()); if (!r.empty()) return oAttrW(r.c_str(), l, i); } return oAttrA(n, l, i); }
static HANDLE WINAPI hFindW(LPCWSTR n, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS o, LPVOID f, DWORD x) { auto r = safe(n); return oFindW(r.empty() ? n : r.c_str(), l, d, o, f, x); }

static DWORD WINAPI worker(LPVOID) {
    std::call_once(initOnce, setup);
    if (ready) { std::lock_guard<std::mutex> l(buildMx); Busy g; std::error_code ec; if (!fs::is_directory(cacheDir, ec)) try { prepared(); } catch (std::exception& e) { logf("ERROR: %s", e.what()); ready = false; std::string m = e.what(); notice = L"Your avatar could not be used, so the game will run normally.\n\nReason: " + std::wstring(m.begin(), m.end()); } }
    if (!notice.empty()) MessageBoxW(nullptr, notice.c_str(), L"VRoid Avatar mod", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST);
    return 0;
}
static HMODULE systemDinput() { static HMODULE h = [] { wchar_t p[MAX_PATH]; UINT n = GetSystemDirectoryW(p, MAX_PATH - 14); lstrcpyW(p + n, L"\\dinput8.dll"); return LoadLibraryW(p); }(); return h; }
template <class R, class... A> static R fwd(const char* n, R bad, A... a) { auto f = (R(WINAPI*)(A...))(void*)GetProcAddress(systemDinput(), n); return f ? f(a...) : bad; }
extern "C" {
HRESULT WINAPI P_DirectInput8Create(HINSTANCE h, DWORD v, const void* r, void** o, void* u) { return fwd<HRESULT>("DirectInput8Create", E_FAIL, h, v, r, o, u); }
HRESULT WINAPI P_DllCanUnloadNow() { return S_FALSE; }
HRESULT WINAPI P_DllGetClassObject(const void* c, const void* i, void** o) { return fwd<HRESULT>("DllGetClassObject", E_FAIL, c, i, o); }
HRESULT WINAPI P_DllRegisterServer() { return S_OK; }
HRESULT WINAPI P_DllUnregisterServer() { return S_OK; }
void* WINAPI P_GetdfDIJoystick() { return fwd<void*>("GetdfDIJoystick", nullptr); }
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID) {
    if (why != DLL_PROCESS_ATTACH) return TRUE;
    self = h; DisableThreadLibraryCalls(h); wchar_t e[MAX_PATH * 4]; GetModuleFileNameW(nullptr, e, MAX_PATH * 4); auto exe = lower(utf8(fs::path(e).filename().wstring()));
    if (exe.find("yakuzakiwami") != 0 || exe.find("kiwami2") != std::string::npos || exe.find("kiwami3") != std::string::npos) return TRUE;   // launchers, tools and other games: act as plain dinput8
    if (MH_Initialize() != MH_OK) return TRUE;
    auto hook = [](const char* n, void* d, void** o) { MH_CreateHookApi(L"kernelbase", n, d, o); };
    hook("CreateFileW", (void*)hCreateW, (void**)&oCreateW); hook("CreateFileA", (void*)hCreateA, (void**)&oCreateA); hook("CreateFile2", (void*)hCreate2, (void**)&oCreate2);
    hook("GetFileAttributesExW", (void*)hAttrW, (void**)&oAttrW); hook("GetFileAttributesExA", (void*)hAttrA, (void**)&oAttrA); hook("FindFirstFileExW", (void*)hFindW, (void**)&oFindW);
    installRenderHooks(phys); MH_EnableHook(MH_ALL_HOOKS); if (HANDLE t = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr)) CloseHandle(t);
    return TRUE;
}
