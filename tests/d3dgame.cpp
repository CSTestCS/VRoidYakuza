// Stand-in for the game's renderer: loads the player model through hooked file calls and draws it with Direct3D 11.
// YakuzaKiwami.exe <layout 0-2> <upload: map|update|ring> <context: imm|def> <out.ppm> [motion, default 1]
#include "../src/convert.cpp"
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <cstdarg>
#include <cstdio>
extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE, DWORD, const void*, void**, void*);
void logf(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); puts(""); }
static Bytes slurp(const wchar_t* n) { HANDLE f = CreateFileW(n, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0); if (f == INVALID_HANDLE_VALUE) fail("open"); Bytes b(GetFileSize(f, 0)); DWORD r; ReadFile(f, b.data(), (DWORD)b.size(), &r, 0); CloseHandle(f); return b; }
#define OK(x) do { HRESULT h_ = (x); if (FAILED(h_)) { printf("D3D error %08lx line %d\n", h_, __LINE__); return 1; } } while (0)
struct Vtx { float p[3], n[3], uv[2], w[4]; u8 b[4]; }; struct Part { u32 tri, first, base; std::vector<int> list; int tex; bool blend; };
int main(int c, char** v) try {
    if (GetTickCount() == 1) DirectInput8Create(0, 0, 0, 0, 0);
    int layout = atoi(v[1]); std::string up = v[2]; bool def = !strcmp(v[3], "def"); size_t st = matrixStride(layout); const int W = 720, H = 720;
    WNDCLASSA wc{}; wc.lpfnWndProc = DefWindowProcA; wc.lpszClassName = "t"; RegisterClassA(&wc); HWND w = CreateWindowA("t", "t", WS_POPUP, 0, 0, W, H, 0, 0, 0, 0);
    DXGI_SWAP_CHAIN_DESC sd{}; sd.BufferDesc = {W, H, {60, 1}, DXGI_FORMAT_R8G8B8A8_UNORM}; sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 1; sd.OutputWindow = w; sd.Windowed = TRUE;
    ID3D11Device* d; ID3D11DeviceContext *im, *x; IDXGISwapChain* sc; D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0; OK(D3D11CreateDeviceAndSwapChain(0, D3D_DRIVER_TYPE_HARDWARE, 0, 0, &fl, 1, D3D11_SDK_VERSION, &sd, &sc, &d, 0, &im)); x = im; if (def) OK(d->CreateDeferredContext(0, &x));
    Par par(slurp(L"data/chara/w64/adv/c_cm_kiryu/mesh.par")); Gmd g(par.read(par.find("c_cm_kiryu.gmd"))); std::vector<Vtx> vs; std::vector<u16> is; std::vector<Part> parts; std::vector<std::string> tn;
    View vb = g.v(VBUF), vd{g.s[VDATA], g.vbe}, ix = g.v(INDEX), ml = g.v(MLIST);
    for (size_t i = 0; i < g.count(MESH); i++) { MeshRef m = meshAt(g, i); if (m.triN < 9 || g.nodes[m.node].name.compare(0, 4, "[l0]") || g.nodes[m.node].name != "[l0]body") continue; Layout l = parseLayout(vbFlags(g, m.vb)); size_t s = vb.r32(m.vb * 32 + 24), o = vb.r32(m.vb * 32 + 16);
        Part p{m.triN, (u32)is.size(), (u32)vs.size(), {}, 0, lower(g.str(SHADER, g.v(ATTR).r32(m.attr * 128 + 8)))[3] == 'b'}; std::string t = g.str(TEX, attrTex(g, m.attr, 0)); for (p.tex = 0; p.tex < (int)tn.size() && tn[p.tex] != t; p.tex++); if (p.tex == (int)tn.size()) tn.push_back(t);
        for (u32 k = 0; k < m.triN; k++) is.push_back(ix.r16((m.triO + k) * 2)); for (u32 k = 0; k < m.listN; k++) p.list.push_back(ml.d[m.listO + 1 + k]);
        for (u32 k = 0; k < m.count; k++) { size_t a = o + (m.base + (size_t)k) * s; Vtx q; for (int j = 0; j < 3; j++) { q.p[j] = rdComp(vd, a, l.pos, j); q.n[j] = rdComp(vd, a, l.normal, j); if (l.normal.fmt > 1) q.n[j] = q.n[j] * 2 - 1; } for (int j = 0; j < 2; j++) q.uv[j] = rdComp(vd, a, l.uv[0], j); for (int j = 0; j < 4; j++) { q.w[j] = rdComp(vd, a, l.weight, j); q.b[j] = vd.d[a + l.bone.off + j]; } vs.push_back(q); }
        parts.push_back(p); }
    printf("%zu parts, %zu vertices\n", parts.size(), vs.size());
    D3D11_SUBRESOURCE_DATA sr{vs.data()}; D3D11_BUFFER_DESC bd{(UINT)(vs.size() * sizeof(Vtx)), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER}; ID3D11Buffer *B, *I, *cbS, *cbP; OK(d->CreateBuffer(&bd, &sr, &B)); sr.pSysMem = is.data(); bd.ByteWidth = (UINT)is.size() * 2; bd.BindFlags = D3D11_BIND_INDEX_BUFFER; OK(d->CreateBuffer(&bd, &sr, &I));
    const UINT CB = 16 * 4 + 32 * 64; bd = {64, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER}; OK(d->CreateBuffer(&bd, 0, &cbS)); bool map = up != "update"; bool ring = up == "ring"; ID3D11DeviceContext1* x1 = nullptr; if (ring) OK(x->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&x1));
    const UINT SLOT = 4096; bd = {ring ? SLOT * 12 : CB, map ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, map ? (UINT)D3D11_CPU_ACCESS_WRITE : 0u}; OK(d->CreateBuffer(&bd, 0, &cbP));
    std::string hl = "cbuffer S:register(b0){float4 cam;float4 a1,a2,a3;} cbuffer P:register(b3){float4 pad[4]; float4 r[128];} Texture2D T; SamplerState s; struct O{float4 p:SV_Position;float3 n:N;float2 u:U;};\n#define ST " + std::to_string(st / 4) + "\n#define COL " + (layout == 2 ? "1" : "0") + R"(
float3 X(uint i,float4 v){i*=ST;
#if COL
return r[i].xyz*v.x+r[i+1].xyz*v.y+r[i+2].xyz*v.z+r[i+3].xyz*v.w;
#else
return float3(dot(r[i],v),dot(r[i+1],v),dot(r[i+2],v));
#endif
}
O V(float3 p:P,float3 n:N,float2 u:U,float4 w:W,uint4 b:B){float3 q=0,m=0;for(int k=0;k<4;k++){q+=X(b[k],float4(p,1))*w[k];m+=X(b[k],float4(n,0))*w[k];} O o;o.p=float4((q.x-cam.x)*cam.w,(q.y-cam.y)*cam.w,.5-(q.z-cam.z)*.2*a1.x,1);o.n=m;o.u=u;return o;}
float4 F(O i):SV_Target{float4 c=T.Sample(s,i.u);clip(c.a-.1);return float4(c.rgb*(.7+.3*saturate(dot(normalize(i.n),normalize(float3(.3,.6,a1.x))))),c.a);})";
    ID3DBlob *vb1, *pb, *er = nullptr; if (FAILED(D3DCompile(hl.data(), hl.size(), 0, 0, 0, "V", "vs_5_0", 0, 0, &vb1, &er)) || FAILED(D3DCompile(hl.data(), hl.size(), 0, 0, 0, "F", "ps_5_0", 0, 0, &pb, &er))) { puts(er ? (char*)er->GetBufferPointer() : "compile"); return 1; }
    ID3D11VertexShader* VS; ID3D11PixelShader* PS; OK(d->CreateVertexShader(vb1->GetBufferPointer(), vb1->GetBufferSize(), 0, &VS)); OK(d->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), 0, &PS)); ID3D11InputLayout* IL;
    D3D11_INPUT_ELEMENT_DESC ie[] = {{"P", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0}, {"N", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12}, {"U", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24}, {"W", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32}, {"B", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, 48}}; OK(d->CreateInputLayout(ie, 5, vb1->GetBufferPointer(), vb1->GetBufferSize(), &IL));
    std::vector<ID3D11ShaderResourceView*> tex; for (auto& n : tn) { Bytes f = par.read(par.find(n + ".dds")); View q{f, false}; UINT th = q.r32(12), tw = q.r32(16); bool d5 = f[87] == '5'; D3D11_TEXTURE2D_DESC t{tw, th, 1, 1, d5 ? DXGI_FORMAT_BC3_UNORM : DXGI_FORMAT_BC1_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE}; D3D11_SUBRESOURCE_DATA s{&f[128], tw / 4 * (d5 ? 16 : 8)}; ID3D11Texture2D* T; OK(d->CreateTexture2D(&t, &s, &T)); ID3D11ShaderResourceView* V; OK(d->CreateShaderResourceView(T, 0, &V)); tex.push_back(V); }
    ID3D11Texture2D *bb, *dt; OK(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb)); ID3D11RenderTargetView* rt; OK(d->CreateRenderTargetView(bb, 0, &rt)); D3D11_TEXTURE2D_DESC dd{W, H, 1, 1, DXGI_FORMAT_D32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL}; OK(d->CreateTexture2D(&dd, 0, &dt)); ID3D11DepthStencilView* dv; OK(d->CreateDepthStencilView(dt, 0, &dv));
    D3D11_BLEND_DESC bl{}; bl.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 15}; ID3D11BlendState* bs; OK(d->CreateBlendState(&bl, &bs)); D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID, D3D11_CULL_NONE}; rd.DepthClipEnable = TRUE; ID3D11RasterizerState* rs; OK(d->CreateRasterizerState(&rd, &rs));
    float A = c > 5 ? (float)atof(v[5]) : 1; float fz = g.nodes[g.node("asi4_l_n")].old.t.z > g.nodes[g.node("asi3_l_n")].old.t.z ? 1 : -1; int face = g.node("face_c_n"); DWORD t0 = 0; int frames = 0;
    for (bool lastF = false; !lastF; frames++) {
        if (frames == 2) t0 = GetTickCount(); float t = frames < 2 ? 0 : (GetTickCount() - t0) / 1000.f; if (t > 2.6f) { t = 2.6f; lastF = true; }
        Xf world{quatM(0, std::sin(A * .25f * std::sin(t * 5)), 0, std::cos(A * .25f * std::sin(t * 5))), {A * .25f * std::sin(t * 7), A * .03f * std::sin(t * 14), 0}}; std::vector<Xf> P(g.nodes.size()); for (int i : g.order) { auto& n = g.nodes[i]; Xf l = n.old; if (n.parent >= 0) { auto& p = g.nodes[n.parent].old; M3 q = p.m.inverse(); l = {q * n.old.m, q * (n.old.t - p.t)}; } if (i == face) l.m = quatM(std::sin(A * .2f * std::sin(t * 6)), 0, 0, std::cos(A * .2f * std::sin(t * 6))) * l.m; P[i] = n.parent >= 0 ? P[n.parent] * l : world * l; }
        float cam[16] = {world.t.x, .97f + world.t.y, 0, 1.f, fz}; x->UpdateSubresource(cbS, 0, 0, cam, 0, 0); float bg[4] = {.55f, .6f, .65f, 1}; x->ClearRenderTargetView(rt, bg); x->ClearDepthStencilView(dv, D3D11_CLEAR_DEPTH, 1, 0); x->OMSetRenderTargets(1, &rt, dv); D3D11_VIEWPORT vp{0, 0, W, H, 0, 1}; x->RSSetViewports(1, &vp); x->RSSetState(rs);
        UINT s = sizeof(Vtx), z = 0; x->IASetVertexBuffers(0, 1, &B, &s, &z); x->IASetIndexBuffer(I, DXGI_FORMAT_R16_UINT, 0); x->IASetInputLayout(IL); x->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); x->VSSetShader(VS, 0, 0); x->PSSetShader(PS, 0, 0); x->VSSetConstantBuffers(0, 1, &cbS);
        for (int pass = 0; pass < 2; pass++) for (size_t pi = 0; pi < parts.size(); pi++) { auto& p = parts[pi]; if (p.blend != !!pass) continue; std::vector<float> cb(CB / 4); for (size_t k = 0; k < p.list.size(); k++) { int n = -1; for (size_t i = 0; i < g.nodes.size(); i++) if (g.nodes[i].matrix == p.list[k] && g.nodes[i].name[0] != '[') n = (int)i; Xf inv{g.nodes[n].old.m.inverse(), {}}; inv.t = inv.m * g.nodes[n].old.t * -1; float* o = &cb[16 + st * k]; if (st == 16) o[15] = 1; writeMatrix(o, layout, P[n] * inv); }
            if (map) { D3D11_MAPPED_SUBRESOURCE m; OK(x->Map(cbP, 0, !ring || (!pi && !pass) ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m)); memcpy((u8*)m.pData + (ring ? SLOT * pi : 0), cb.data(), CB); x->Unmap(cbP, 0); } else x->UpdateSubresource(cbP, 0, 0, cb.data(), 0, 0);
            UINT f = (UINT)pi * SLOT / 16, n = SLOT / 16; if (ring) x1->VSSetConstantBuffers1(3, 1, &cbP, &f, &n); else if (!pi) x->VSSetConstantBuffers(3, 1, &cbP); else x->VSSetConstantBuffers(3, 1, &cbP);
            x->OMSetBlendState(p.blend ? bs : nullptr, 0, ~0u); x->PSSetShaderResources(0, 1, &tex[p.tex]); if (frames & 1) x->DrawIndexedInstanced(p.tri, 1, p.first, p.base, 0); else x->DrawIndexed(p.tri, p.first, p.base); if (!ring) { ID3D11Buffer* now; x->VSGetConstantBuffers(3, 1, &now); if (now != cbP) { puts("binding not restored"); return 1; } now->Release(); } }
        if (def) { ID3D11CommandList* cl; OK(x->FinishCommandList(FALSE, &cl)); im->ExecuteCommandList(cl, FALSE); cl->Release(); }
        if (lastF) { D3D11_TEXTURE2D_DESC q; bb->GetDesc(&q); q.Usage = D3D11_USAGE_STAGING; q.BindFlags = 0; q.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ID3D11Texture2D* r; OK(d->CreateTexture2D(&q, 0, &r)); im->CopyResource(r, bb); D3D11_MAPPED_SUBRESOURCE m; OK(im->Map(r, 0, D3D11_MAP_READ, 0, &m)); FILE* o = fopen(v[4], "wb"); fprintf(o, "P6 %d %d 255\n", W, H); for (int y = 0; y < H; y++) for (int i = 0; i < W; i++) fwrite((u8*)m.pData + y * m.RowPitch + i * 4, 1, 3, o); fclose(o); }
        OK(sc->Present(0, 0));
    }
    printf("%d frames\n", frames); return 0;
} catch (std::exception& e) { printf("ERROR %s\n", e.what()); return 1; }
