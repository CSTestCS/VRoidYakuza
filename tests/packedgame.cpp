// Stand-in for the 2025 release: every file goes through one lookup function; characters live inside data/chara.par.
#include <windows.h>
#include <cstdio>
#include <string>
extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE, DWORD, const void*, void**, void*);
extern "C" { __attribute__((section(".rdata"), used)) const char table[] = "\0c_cm_bone\0c_cm_bonework\0"; char object[0x200]; long long call_entry(long long, char*);
__attribute__((noinline)) long long entry(long long a, char* path, long long c, long long d, long long e, long long f, long long g, long long h, long long i, long long j, long long k, long long l, long long m) {
    if (a != 7 || c != 3 || d != 4 || e != 5 || f != 6 || g != 7 || h != 8 || i != 9 || j != 10 || k != 11 || l != 12 || m != 13) puts("ARGUMENTS DAMAGED");
    static int n = 0; HANDLE q = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0); if (q == INVALID_HANDLE_VALUE) { printf("from archive: %s\n", path); return 0; }
    LARGE_INTEGER z; GetFileSizeEx(q, &z); std::string b(z.QuadPart, 0); DWORD r; ReadFile(q, &b[0], (DWORD)b.size(), &r, 0); CloseHandle(q); std::string o = "got" + std::to_string(n++) + ".par"; FILE* w = fopen(o.c_str(), "wb"); fwrite(b.data(), 1, b.size(), w); fclose(w); printf("loose %s %lu -> %s\n", path, r, o.c_str()); return 1; } }
asm(".globl call_entry\ncall_entry:\npush %rbx\nsub $0x70,%rsp\nlea object(%rip),%rbx\nmov $3,%r8d\nmov $4,%r9d\nmovq $5,0x20(%rsp)\nmovq $6,0x28(%rsp)\nmovq $7,0x30(%rsp)\nmovq $8,0x38(%rsp)\nmovq $9,0x40(%rsp)\nmovq $10,0x48(%rsp)\nmovq $11,0x50(%rsp)\nmovq $12,0x58(%rsp)\nmovq $13,0x60(%rsp)\ncall entry\nmov %ax,0x100(%rbx)\nlea 0x20(%rsp),%rcx\nadd $0x70,%rsp\npop %rbx\nret\n");
int main(int c, char**) { if (c > 9) DirectInput8Create(0, 0, 0, 0, 0); Sleep(1500);
    for (const char* p : {"data/chara_common/bone.par", "data/chara/ngen/adv//c_cm_kiryu/mesh.par", "data/chara/ngen/adv/c_cm_other/mesh.par", "data/chara/ngen/adv/c_cm_kiryu_boy/mesh.par", "data/chara/ngen/adv/c_cm_kiryu/mesh.par"}) { char b[256]; strcpy(b, p); call_entry(7, b); }
    volatile const char* t = table; printf("skeleton: %s\n", (const char*)t + 1); }
