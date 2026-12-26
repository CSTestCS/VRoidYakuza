// Loaded by the game as dinput8.dll (or as an .asi). Redirects the player character's model files to
// converted copies kept in VRoidAvatar\cache. No game file is ever modified.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cstdarg>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include "../third_party/minhook/include/MinHook.h"
#include "convert.h"
#include "render.h"
void saveDiagnostic(const Bytes& b);
namespace fs = std::filesystem;
static const char* VERSION = "2.1";
static HMODULE self; static fs::path base; static std::mutex logMx, buildMx; static std::once_flag initOnce; static thread_local int busy = 0;
struct Busy { Busy() { busy++; } ~Busy() { busy--; } };

void logf(const char* f, ...) { char b[8192]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); std::lock_guard<std::mutex> l(logMx); Busy g; std::ofstream(base / "log.txt", std::ios::app) << b << "\n"; }
static Bytes readFile(const fs::path& p) { std::ifstream f(p, std::ios::binary); if (!f) fail("cannot read a required file"); f.seekg(0, std::ios::end); Bytes b((size_t)f.tellg()); f.seekg(0); f.read((char*)b.data(), b.size()); if (!f) fail("cannot read a required file"); return b; }
static void writeFile(const fs::path& p, const Bytes& b) { fs::create_directories(p.parent_path()); fs::path t = p; t += L".tmp"; { std::ofstream f(t, std::ios::binary); f.write((const char*)b.data(), b.size()); if (!f) fail("cannot write to the VRoidAvatar\\cache folder (disk full or read-only?)"); } fs::rename(t, p); }
static std::string utf8(const std::wstring& w) { int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), 0, 0, 0, 0); std::string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, 0, 0); return s; }
static std::string hex(u64 v) { char b[20]; snprintf(b, sizeof b, "%016llx", (unsigned long long)v); return b; }
void saveDiagnostic(const Bytes& b) { Busy g; try { writeFile(base / "diagnostic.bin", b); } catch (...) {} }
static u64 stampOf(const fs::path& p, u64 h) { auto n = p.wstring(); for (auto& c : n) { if (c == '/') c = '\\'; else if (c >= 'A' && c <= 'Z') c += 32; } u64 a[2] = {(u64)fs::file_size(p), (u64)fs::last_write_time(p).time_since_epoch().count()}; return fnv(a, 16, fnv(n.data(), n.size() * 2, h)); }

static bool ready = false, ownProportions = true; static std::unique_ptr<Prepared> P; static fs::path avatarFile, cacheDir; static std::wstring notice; static Options opt; static PhysicsOptions phys; static bool physics = true; static float measured = 0;
static bool isPlayer(const std::wstring& folder) { return folder.size() >= 10 && folder[0] == 'c' && folder[1] == '_' && folder.compare(4, 6, L"_kiryu") == 0 && (folder.size() == 10 || folder[10] == '_') && folder.find(L"_boy") == std::wstring::npos; }
static fs::path dataDir;
static std::vector<std::string> bareNames{"naked"}; static bool isBare(const std::string& folder) { for (auto& n : bareNames) if (folder.find(n) != std::string::npos) return true; return false; }

// ---- Files as the game sees them: loose on disk, or inside a large archive (data/chara.par holding ngen/adv/...) ----
struct Item { std::wstring name; u64 stamp; std::function<Bytes()> read; };
static std::map<std::wstring, std::shared_ptr<ParIndex>> archives;       // null: exists but unusable
static std::shared_ptr<ParIndex> archive(const fs::path& p) {
    auto k = p.wstring(); auto i = archives.find(k); if (i != archives.end()) return i->second; std::shared_ptr<ParIndex> x; std::error_code ec; if (!fs::is_regular_file(p, ec)) return nullptr;
    try { std::ifstream f(p, std::ios::binary); if (!f) fail("cannot open"); x = std::make_shared<ParIndex>(f); } catch (std::exception& e) { logf("archive %s: %s", utf8(p.filename().wstring()).c_str(), e.what()); } return archives[k] = x;
}
// All .par files of one folder.
static std::vector<Item> folderItems(const fs::path& dir) {
    std::vector<Item> v; std::error_code ec;
    if (fs::is_directory(dir, ec)) for (auto& f : fs::directory_iterator(dir)) if (f.is_regular_file() && lower(utf8(f.path().extension().wstring())) == ".par") { fs::path p = f.path(); v.push_back({p.filename().wstring(), stampOf(p, 3), [p] { return readFile(p); }}); }
    if (v.empty()) { std::wstring rest = dir.filename().wstring(); for (fs::path up = dir.parent_path(); up.has_parent_path() && up != up.parent_path() && rest.size() < 200; rest = up.filename().wstring() + L"/" + rest, up = up.parent_path()) {
        fs::path a = up; a += L".par"; auto x = archive(a); if (!x) continue; int d = x->folder(lower(utf8(rest))); if (d < 0) continue;
        for (u64 i = x->dirs[d].f[3], e = i + x->dirs[d].f[2]; i < e && i < x->files.size(); i++) { auto& f = x->files[i]; if (!endsWith(lower(f.name), ".par")) continue; u64 q[2] = {f.offset, f.stored}; v.push_back({fs::path(f.name).wstring(), fnv(q, 16, stampOf(a, 5)), [a, x, i] { std::ifstream in(a, std::ios::binary); return x->read(in, (size_t)i); }}); }
        if (!v.empty()) { static std::set<std::wstring> told; if (told.insert(a.wstring()).second) logf("characters are packed inside %s", utf8(a.filename().wstring()).c_str()); break; } } }
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.name < b.name; }); return v;
}

// ---- The removable top: one picture per texture, which the player sorts into two folders ------------------------------
static fs::path keptOn() { return base / "Clothing" / "Stays on"; } static fs::path thrownOff() { return base / "Clothing" / "Thrown off"; }
static bool wantPictures = false; static u64 avatarStamp = 0;
static std::vector<std::string> pngs(const fs::path& d) { std::vector<std::string> v; std::error_code ec; if (fs::is_directory(d, ec)) for (auto& f : fs::directory_iterator(d)) if (f.is_regular_file() && lower(utf8(f.path().extension().wstring())) == ".png") v.push_back(utf8(f.path().filename().wstring())); std::sort(v.begin(), v.end()); return v; }
static fs::path fromUtf8(const std::string& s) { int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), 0, 0); std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n); return w; }
static bool picturesCurrent() { std::error_code ec; std::ifstream f(base / "Clothing" / "list.txt"); std::string l; return fs::is_directory(keptOn(), ec) && fs::is_directory(thrownOff(), ec) && std::getline(f, l) && l == hex(avatarStamp) && pngs(keptOn()).size() + pngs(thrownOff()).size() > 0; }
static void sortClothes(Prepared& p) {
    p.top.clear(); try {
        auto G = listGarments(p.av, wantPictures);
        if (wantPictures) { wantPictures = false; std::error_code ec; auto bare = [](const std::string& n) { size_t i = 0; while (i < n.size() && n[i] >= '0' && n[i] <= '9') i++; return n.substr(i); };
            // A changed avatar gets new pictures; what was chosen before is kept where the names still match. Only pictures made here are removed.
            std::set<std::string> chosen; { std::ifstream f(base / "Clothing" / "list.txt"); std::string l; std::getline(f, l); while (std::getline(f, l)) { if (l.empty() || l.find_first_of("/\\") != std::string::npos) continue; auto n = fromUtf8(l); if (fs::exists(thrownOff() / n, ec)) chosen.insert(bare(l)); fs::remove(thrownOff() / n, ec); fs::remove(keptOn() / n, ec); } }
            fs::create_directories(keptOn()); fs::create_directories(thrownOff()); std::string list = hex(avatarStamp) + "\n"; for (auto& g : G) { auto n = g.name + ".png"; writeFile((chosen.count(bare(n)) ? thrownOff() : keptOn()) / fromUtf8(n), g.png); list += n + "\n"; }
            writeFile(base / "Clothing" / "list.txt", Bytes(list.begin(), list.end())); logf("clothing: pictures of %zu textures are in VRoidAvatar\\Clothing", G.size()); }
        std::string told; for (auto& n : pngs(thrownOff())) { size_t i = (size_t)atoi(n.c_str()); if (i < 1 || i > G.size()) continue; for (int m : G[i - 1].mats) p.top.insert(m); told += (told.empty() ? "" : ", ") + G[i - 1].name; }
        bool left = false; for (auto& t : p.av.tris) left |= !p.top.count(t.mat); if (!left) { logf("clothing: every texture is in \"Thrown off\", so nothing would be left; the choice is ignored"); p.top.clear(); } else if (!told.empty()) logf("clothing: thrown off in shirtless scenes: %s", told.c_str());
    } catch (std::exception& e) { logf("clothing: %s", e.what()); }
}
static Prepared& prepared();
static void setup() {
    Busy g; wchar_t buf[MAX_PATH * 4]; GetModuleFileNameW(nullptr, buf, MAX_PATH * 4); fs::path exe = buf; GetModuleFileNameW(self, buf, MAX_PATH * 4); fs::path dll = buf;
    std::error_code ec; base = exe.parent_path() / L"VRoidAvatar"; if (!fs::is_directory(base, ec) && fs::is_directory(dll.parent_path() / L"VRoidAvatar", ec)) base = dll.parent_path() / L"VRoidAvatar";
    fs::create_directories(base, ec); fs::remove(base / "log.txt", ec); fs::remove(base / "diagnostic.bin", ec);
    logf("VRoid Avatar mod %s, game: %s", VERSION, utf8(exe.filename().wstring()).c_str());
    try {
        std::ifstream ini(base / "settings.ini"); std::string line; while (std::getline(ini, line)) { auto e = line.find('='); if (e == std::string::npos || line[0] == ';') continue; std::string k = lower(line.substr(0, e)); k.erase(k.find_last_not_of(" \t") + 1); if (k == "shirtlessoutfits") { bareNames.clear(); std::string w; for (char c : lower(line.substr(e + 1)) + ",") if (c == ',') { if (!w.empty()) bareNames.push_back(w); w.clear(); } else if ((u8)c > ' ') w += c; } double v = atof(line.c_str() + e + 1);
            if (k == "maxtexturesize" && (v == 1024 || v == 2048 || v == 4096 || v == 8192)) opt.texSize = (int)v; if (k == "heightadjust" && v >= .5 && v <= 1.5) opt.heightAdjust = (float)v; if (k == "ownproportions") ownProportions = v != 0; if (k == "physics") physics = v != 0; if (k == "physicsstrength" && v >= .1 && v <= 5) phys.strength = (float)v; if (k == "physicsmovement" && v >= 0 && v <= 1) phys.movement = (float)v; }
        phys.swing = physics; phys.proportions = ownProportions; if (!physics) logf("physics: switched off in settings.ini"); if (physics || ownProportions) setRenderOptions(phys); else removeRenderHooks();
        fs::file_time_type newest{}; for (auto& f : fs::directory_iterator(base)) if (f.is_regular_file() && lower(utf8(f.path().extension().wstring())) == ".vrm" && (avatarFile.empty() || f.last_write_time() > newest)) { avatarFile = f.path(); newest = f.last_write_time(); }
        if (avatarFile.empty()) { notice = L"No avatar found yet.\n\nExport your character from VRoid Studio as a .vrm file and put it in this folder:\n\n" + base.wstring() + L"\n\nThen start the game again. For now, the game will run normally."; logf("no .vrm file found"); return; }
        logf("avatar file: %s", utf8(avatarFile.filename().wstring()).c_str());
        avatarStamp = stampOf(avatarFile, fnv("clothes", 7)); wantPictures = !picturesCurrent(); if (wantPictures) prepared();
        // Target height: measured from the player's standard game model.
        for (auto d : {exe.parent_path() / "data", exe.parent_path() / "media" / "data", exe.parent_path().parent_path() / "data", exe.parent_path().parent_path() / "media" / "data"}) if (fs::is_directory(d / "chara", ec) || fs::is_directory(d / "chara_common", ec) || fs::exists(d / "chara.par", ec)) { dataDir = d; break; }
        u64 key = stampOf(avatarFile, fnv(VERSION, strlen(VERSION))); key = fnv(&opt, sizeof opt, key); key = fnv(&ownProportions, 1, key); for (auto& n : pngs(thrownOff())) { int i = atoi(n.c_str()); key = fnv(&i, 4, key); } for (auto& n : bareNames) key = fnv(n.c_str(), n.size() + 1, key);
        if (!dataDir.empty()) { for (auto sub : {"chara/ngen/adv/c_cm_kiryu", "chara/w64/adv/c_cm_kiryu", "chara/ngen/auth/c_cm_kiryu", "chara/ngen/auth/c_am_kiryu", "chara/w64/auth/c_cm_kiryu", "chara/w64/auth/c_am_kiryu", "chara/w64/auth/c_at_kiryu"}) { if (measured > 0) break; try { for (auto& it : folderItems(dataDir / fs::path(sub).make_preferred())) if (lower(utf8(it.name)) == "mesh.par") { Par p(it.read()); for (size_t i = 0; i < p.files.size(); i++) if (endsWith(lower(p.files[i].name), ".gmd")) measured = std::max(measured, gmdHeight(p.read(i))); } } catch (std::exception& e) { logf("height check: %s", e.what()); } } }
        else logf("game data folder not found next to the game program");
        if (measured < 1.6f || measured > 2.1f) { logf("using the standard height of 1.84 m (measured %.3f)", measured); measured = 1.84f; } else logf("target height %.3f m", measured);
        key = fnv(&measured, 4, key); cacheDir = base / "cache" / hex(key);
        if (fs::is_directory(base / "cache", ec)) for (auto& d : fs::directory_iterator(base / "cache")) { auto n = utf8(d.path().filename().wstring()); if (d.is_directory() && n.size() == 16 && n.find_first_not_of("0123456789abcdef") == std::string::npos && d.path() != cacheDir) fs::remove_all(d.path(), ec); }
        ready = true;
    } catch (std::exception& e) { logf("ERROR: %s", e.what()); notice = L"The avatar could not be prepared, so the game will run normally.\n\nSee log.txt in the VRoidAvatar folder."; }
}
static Prepared& prepared() { if (!P) { DWORD t = GetTickCount(); P = std::make_unique<Prepared>(prepareAvatar(readFile(avatarFile), opt, sortClothes)); logf("avatar prepared in %lu ms", GetTickCount() - t); } P->targetHeight = measured; return *P; }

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
static std::wstring shortPath(const fs::path& p) { wchar_t c[MAX_PATH * 4]; DWORD n = GetCurrentDirectoryW(MAX_PATH * 4, c); std::wstring d(c, n), f = p.wstring(); if (n && f.size() > n + 1 && !_wcsnicmp(f.c_str(), d.c_str(), n)) { f = f.substr(n); while (!f.empty() && (f[0] == '\\' || f[0] == '/')) f.erase(0, 1); } return f; }
// Records how the game asks for characters, so that a log is enough to find out why a model was not replaced.
static void note(const char* how, const std::wstring& s) {
    static std::mutex m; static std::set<std::wstring> seen; bool k = s.find(L"kiryu") != std::wstring::npos; if (!k && s.find(L"chara") == std::wstring::npos) return; std::lock_guard<std::mutex> l(m); if (seen.size() >= (k ? 160u : 40u) || !seen.insert(s).second) return;
    std::wstring t = s; if (!dataDir.empty()) { auto d = dataDir.wstring(); for (auto& c : d) if (c >= 'A' && c <= 'Z') c += 32; if (!t.compare(0, d.size(), d)) t = L"data" + t.substr(d.size()); } logf("%s: %s", how, utf8(t).c_str());
}
// logical: the game's own file lookup, where the name may also refer to a file inside an archive.
static std::wstring redirect(const wchar_t* name, bool logical) {
    if (busy || !name || !*name) return L"";
    size_t raw = wcslen(name); bool par = raw >= 4 && !_wcsicmp(name + raw - 4, L".par"); if (!par && !wcsstr(name, L"kiryu")) return L"";
    wchar_t full[2048]; DWORD n = GetFullPathNameW(name, 2048, full, nullptr); if (!n || n >= 2048) return L"";      // also removes doubled slashes
    std::wstring s = full; for (auto& c : s) { if (c == '\\') c = '/'; else if (c >= 'A' && c <= 'Z') c += 32; }
    if (s.find(L"/vroidavatar/") != std::wstring::npos) return L""; if (ready) { Busy g; note(logical ? "game asks for" : "game opens", fs::path(s).make_preferred().wstring()); } if (!par) return L"";
    size_t slash = s.rfind('/'); if (slash == std::wstring::npos || !slash) return L"";
    std::wstring leaf = s.substr(slash + 1); size_t prev = s.rfind('/', slash - 1); std::wstring folder = s.substr(prev == std::wstring::npos ? 0 : prev + 1, slash - (prev == std::wstring::npos ? 0 : prev + 1));
    bool skel = folder == L"chara_common" && leaf == L"bone.par", chr = isPlayer(folder) && s.find(L"/chara") != std::wstring::npos;
    if (!skel && !chr) return L"";
    std::call_once(initOnce, setup); if (!ready || (skel && !ownProportions)) return L"";
    Busy g; std::lock_guard<std::mutex> l(buildMx);
    fs::path src = full, dir = src.parent_path(); std::error_code ec; if (!logical && !fs::is_regular_file(src, ec)) return L"";
    std::wstring id = skel ? src.wstring() : dir.wstring(); if (failed.count(id)) return L"";
    try {
        auto files = folderItems(dir); if (files.empty()) { failed.insert(id); logf("no model archives found for %s", utf8(dir.filename().wstring()).c_str()); return L""; }
        if (skel) {
            auto it = std::find_if(files.begin(), files.end(), [](auto& f) { return lower(utf8(f.name)) == "bone.par"; }); if (it == files.end()) return L"";
            fs::path out = cacheDir / hex(it->stamp) / leaf;
            if (!fs::exists(out)) { Par p(it->read()); int i = p.find("c_cm_bone.gmd"); if (i < 0) fail("standard skeleton not found"); p.add("c_cm_bonv.gmd", convertSkeleton(p.read(i), prepared(), NEW_SKEL), i); writeFile(out, p.write()); }
            if (!skeletonDone) { skeletonDone = true; int h = switchSkeleton(); logf(h ? "player skeleton: avatar proportions active (%d)" : "player skeleton: name not found in the game program, standard skeleton stays in use (%d)", h); }
            return out.wstring();
        }
        u64 k = 11; for (auto& f : files) k = fnv(&f.stamp, 8, fnv(f.name.data(), f.name.size() * 2, k)); fs::path out = cacheDir / hex(k);
        if (!fs::exists(out / "done")) {
            DWORD t = GetTickCount(); logf("converting %s", utf8(dir.parent_path().filename().wstring() + L"/" + dir.filename().wstring()).c_str()); std::vector<std::unique_ptr<Par>> own; std::vector<Par*> ps; std::vector<fs::path> names;
            for (auto& f : files) { Bytes b = f.read(); if (!Par::looksLikePar(b)) continue; own.push_back(std::make_unique<Par>(std::move(b))); ps.push_back(own.back().get()); names.push_back(f.name); }
            std::string folder = lower(utf8(dir.filename().wstring())); bool bare = isBare(folder); auto& A = prepared(); fs::path tags = cacheDir / "models"; { std::ifstream f(tags); u32 n = 0; if (f >> n) A.models = n; } if (const char* e = getenv("VROID_LIST_MAX")) A.listMax = (size_t)atoi(e); if (bare) logf(A.top.empty() ? "  shirtless outfit, but no picture is in Clothing\\Thrown off: the avatar stays dressed" : "  shirtless outfit: the avatar's top is off");
            Bytes rigs; for (int i : convertCharacter(ps, A, rigs, bare)) writeFile(out / lower(utf8(names[i].wstring())), ps[i]->write());
            { auto n = std::to_string(A.models); writeFile(tags, Bytes(n.begin(), n.end())); } writeFile(out / "done", rigs); logf("done in %lu ms", GetTickCount() - t);
        }
        if (physics || ownProportions) try { Bytes rigs = readFile(out / "done"); if (!rigs.empty()) addRigs(rigs); } catch (std::exception& e) { logf("physics: %s", e.what()); }
        out /= leaf; return fs::exists(out) ? out.wstring() : L"";
    } catch (std::exception& e) { failed.insert(id); logf("ERROR: %s (original file will be used): %s", utf8(dir.filename().wstring()).c_str(), e.what()); return L""; }
}

static decltype(&CreateFileW) oCreateW; static decltype(&CreateFileA) oCreateA; static decltype(&CreateFile2) oCreate2; static decltype(&GetFileAttributesExW) oAttrW; static decltype(&GetFileAttributesExA) oAttrA; static decltype(&FindFirstFileExW) oFindW;
static std::wstring wide(const char* a) { if (!a) return L""; UINT cp = AreFileApisANSI() ? CP_ACP : CP_OEMCP; int n = MultiByteToWideChar(cp, 0, a, -1, 0, 0); std::wstring w(n > 0 ? n : 1, 0); MultiByteToWideChar(cp, 0, a, -1, &w[0], n); w.resize(w.size() - 1); return w; }
struct KeepError { DWORD e = GetLastError(); void restore() { SetLastError(e); } };
static std::wstring safe(const wchar_t* n, bool logical = false) { KeepError k; std::wstring r; try { r = redirect(n, logical); } catch (...) {} k.restore(); return r; }
static bool mayMatch(const char* a) { if (busy || !a) return false; size_t n = strlen(a); return n > 4 && (!_stricmp(a + n - 4, ".par") || strstr(a, "kiryu")); }
static bool reading(DWORD acc, DWORD disp) { return !(acc & (GENERIC_WRITE | FILE_WRITE_DATA)) && disp == OPEN_EXISTING; }
static HANDLE WINAPI hCreateW(LPCWSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) { std::wstring r = reading(a, d) ? safe(n) : L""; return oCreateW(r.empty() ? n : r.c_str(), a, s, sa, d, f, t); }
static HANDLE WINAPI hCreateA(LPCSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) { if (reading(a, d) && mayMatch(n)) { auto r = safe(wide(n).c_str()); if (!r.empty()) return oCreateW(r.c_str(), a, s, sa, d, f, t); } return oCreateA(n, a, s, sa, d, f, t); }
static HANDLE WINAPI hCreate2(LPCWSTR n, DWORD a, DWORD s, DWORD d, LPCREATEFILE2_EXTENDED_PARAMETERS x) { std::wstring r = reading(a, d) ? safe(n) : L""; return oCreate2(r.empty() ? n : r.c_str(), a, s, d, x); }
static BOOL WINAPI hAttrW(LPCWSTR n, GET_FILEEX_INFO_LEVELS l, LPVOID i) { auto r = safe(n); return oAttrW(r.empty() ? n : r.c_str(), l, i); }
static BOOL WINAPI hAttrA(LPCSTR n, GET_FILEEX_INFO_LEVELS l, LPVOID i) { if (mayMatch(n)) { auto r = safe(wide(n).c_str()); if (!r.empty()) return oAttrW(r.c_str(), l, i); } return oAttrA(n, l, i); }
static HANDLE WINAPI hFindW(LPCWSTR n, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS o, LPVOID f, DWORD x) { auto r = safe(n); return oFindW(r.empty() ? n : r.c_str(), l, d, o, f, x); }

// The game resolves every data file through one function: (this, char* path, ...). Renaming the path there works for
// loose files and for files the game would otherwise take out of an archive. The code patterns come from YakuzaParless (MIT).
typedef INT64 (*FileEntry)(INT64, char*, INT64, INT64, INT64, INT64, INT64, INT64, INT64, INT64, INT64, INT64, INT64); static FileEntry oEntry;
static INT64 hEntry(INT64 a, char* path, INT64 c, INT64 d, INT64 e, INT64 f, INT64 g, INT64 h, INT64 i, INT64 j, INT64 k, INT64 l, INT64 m) {
    if (path && mayMatch(path)) try { auto r = safe(wide(path).c_str(), true); if (!r.empty()) { static std::mutex mx; static std::set<std::string> kept; std::string n = utf8(shortPath(r)); for (auto& q : n) if (q == '\\') q = '/'; bool plain = n.size() < 250; for (u8 q : n) plain &= q < 128; if (plain) { std::lock_guard<std::mutex> l2(mx); path = const_cast<char*>(kept.insert(n).first->c_str()); } else { static bool told = false; if (!told) { told = true; logf("the game folder's path is too long or has special characters"); } } } } catch (...) {}
    return oEntry(a, path, c, d, e, f, g, h, i, j, k, l, m);
}
static u8* findCall(const char* pattern, int skip) {      // address called by the only place that matches, or null
    std::vector<int> pt; for (const char* p = pattern; *p; p++) { if (*p == ' ') continue; if (*p == '?') pt.push_back(-1); else { pt.push_back((int)strtol(std::string(p, 2).c_str(), nullptr, 16)); p++; } }
    auto m = (u8*)GetModuleHandleW(nullptr); auto nt = (IMAGE_NT_HEADERS*)(m + ((IMAGE_DOS_HEADER*)m)->e_lfanew); auto s = IMAGE_FIRST_SECTION(nt); u8* hit = nullptr; auto inCode = [&](u8* x) { for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) if ((s[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) && x >= m + s[i].VirtualAddress && x < m + s[i].VirtualAddress + s[i].Misc.VirtualSize) return true; return false; };
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) { if (!(s[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue; u8 *a = m + s[i].VirtualAddress, *e = a + s[i].Misc.VirtualSize; MEMORY_BASIC_INFORMATION mi;
        while (a < e && VirtualQuery(a, &mi, sizeof mi)) { u8* end = std::min(e, (u8*)mi.BaseAddress + mi.RegionSize); if (mi.State == MEM_COMMIT && !(mi.Protect & (PAGE_NOACCESS | PAGE_GUARD | PAGE_EXECUTE)))
            for (u8* p = a; p + pt.size() + skip + 5 <= end; p++) { p = (u8*)memchr(p, pt[0], end - p); if (!p || p + pt.size() + skip + 5 > end) break; size_t k = 1; while (k < pt.size() && (pt[k] < 0 || p[k] == pt[k])) k++; if (k < pt.size() || p[skip] != 0xE8) continue; INT32 rel; memcpy(&rel, p + skip + 1, 4); u8* t = p + skip + 5 + rel; if (!inCode(t)) continue; if (hit && hit != t) return nullptr; hit = t; }
            a = end; } }
    return hit;
}
static bool hookLookup() {
    u8* t = findCall("E8 ? ? ? ? 66 89 83 ? ? ? ? 48 8D 4C 24", 0); if (!t) t = findCall("48 89 44 24 20 48 8B D5 48 8B 0D ? ? ? ?", 15); if (!t) return false;
    if (MH_CreateHook(t, (void*)hEntry, (void**)&oEntry) != MH_OK || MH_EnableHook(t) != MH_OK) { logf("file lookup: could not be connected"); return true; } logf("file lookup: connected"); return true;
}
// What the installation looks like, for troubleshooting.
static void overview() {
    Busy g; std::error_code ec; if (dataDir.empty()) return; int n = 0; std::string list;
    for (auto& e : fs::directory_iterator(dataDir, ec)) if (n++ < 150) list += " " + utf8(e.path().filename().wstring()) + (e.is_directory(ec) ? "/" : ""); logf("data folder:%s", list.c_str()); std::vector<fs::path> pars;
    for (auto& e : fs::directory_iterator(dataDir, ec)) { auto nm = lower(utf8(e.path().filename().wstring())); if (nm.compare(0, 5, "chara")) continue; if (!e.is_directory(ec)) { if (endsWith(nm, ".par")) pars.push_back(e.path()); continue; }
        std::string l; int c = 0; for (auto i = fs::recursive_directory_iterator(e.path(), fs::directory_options::skip_permission_denied, ec); i != fs::recursive_directory_iterator() && c < 60000; i.increment(ec)) { if (ec) break; c++; auto f = lower(utf8(i->path().lexically_relative(e.path()).generic_wstring())); if (f.find("kiryu") != std::string::npos || i.depth() == 0) if (l.size() < 3000) l += " " + f; if (i.depth() < 2 && endsWith(f, ".par") && pars.size() < 40) pars.push_back(i->path()); } logf("%s/ (%d entries):%s", nm.c_str(), c, l.c_str()); }
    std::lock_guard<std::mutex> l(buildMx); for (auto& p : pars) if (auto x = archive(p)) { std::string t; for (size_t i = 0; i < x->paths.size(); i++) if (x->paths[i].find("kiryu") != std::string::npos && t.size() < 2000) t += " " + x->paths[i]; for (auto& f : x->files) if (lower(f.name).find("kiryu") != std::string::npos && t.size() < 3000) t += " *" + f.name; if (!t.empty() || p.parent_path() == dataDir) logf("%s: %zu folders, %zu files:%s", utf8(p.filename().wstring()).c_str(), x->dirs.size(), x->files.size(), t.c_str()); }
}

static DWORD WINAPI worker(LPVOID) {
    // The program code may still be encrypted by Steam at first, so keep looking for a while.
    CreateThread(nullptr, 0, [](LPVOID) -> DWORD { for (int i = 0; i < 1200; i++) { if (hookLookup()) return 0; Sleep(50); } logf("file lookup: not found in this version of the game"); return 0; }, nullptr, 0, nullptr);
    std::call_once(initOnce, setup);
    if (ready) { std::lock_guard<std::mutex> l(buildMx); Busy g; std::error_code ec; if (!fs::is_directory(cacheDir, ec)) try { prepared(); } catch (std::exception& e) { logf("ERROR: %s", e.what()); ready = false; std::string m = e.what(); notice = L"Your avatar could not be used, so the game will run normally.\n\nReason: " + std::wstring(m.begin(), m.end()); } }
    if (ready) try { overview(); } catch (std::exception& e) { logf("overview: %s", e.what()); }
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
