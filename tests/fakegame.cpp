// Stand-in for the game: imports dinput8.dll, then opens character files the way a game would.
#include <windows.h>
#include <cstdio>
#include <string>
extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE, DWORD, const void*, void**, void*);
extern "C" { __attribute__((section(".rdata"), used)) const char table[] = "\0c_cm_bone\0c_cm_bonework\0xc_cm_bone\0"; }
static void copy(HANDLE f, const char* to) { if (f == INVALID_HANDLE_VALUE) { printf("open failed %s\n", to); return; } LARGE_INTEGER n; GetFileSizeEx(f, &n); std::string b((size_t)n.QuadPart, 0); DWORD r; ReadFile(f, &b[0], (DWORD)b.size(), &r, 0); CloseHandle(f); FILE* o = fopen(to, "wb"); fwrite(b.data(), 1, b.size(), o); fclose(o); printf("%s %lu\n", to, r); }
int main() {
    if (GetTickCount() == 1) DirectInput8Create(0, 0, 0, 0, 0);
    char dir[MAX_PATH]; GetCurrentDirectoryA(MAX_PATH, dir); std::string d = dir; DWORD t = GetTickCount();
    copy(CreateFileA("data/chara_common/bone.par", GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0), "got_bone.par");
    const char* m = "data/chara/w64/adv/c_cm_kiryu/mesh.par"; WIN32_FILE_ATTRIBUTE_DATA a; GetFileAttributesExA(m, GetFileExInfoStandard, &a); printf("attr size %lu\n", a.nFileSizeLow);
    copy(CreateFileW(L"data\\chara\\w64\\adv\\C_CM_Kiryu\\mesh.par", GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_FLAG_OVERLAPPED & 0, 0), "got_mesh.par");
    copy(CreateFileA((d + "/data/chara/w64/adv/c_cm_other/mesh.par").c_str(), GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0), "got_other.par");
    volatile const char* p = table; printf("skeleton names: %s | %s | %s\n", (const char*)p + 1, (const char*)p + 11, (const char*)p + 24); printf("total %lu ms\n", GetTickCount() - t);
}
