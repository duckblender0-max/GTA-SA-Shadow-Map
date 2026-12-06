// ============================================================================
//  ShadowMapping.asi  -  GTA San Andreas 1.0 US (HOODLUM/compact exe 1.0)
//  Real-time shadow mapping, KHONG phai ENB.
//
//  Cach hoat dong:
//   1. Hook vtable cua IDirect3DDevice9 (device cua RenderWare, o 0xC97C28).
//   2. Moi frame "ghi lai" cac draw call opaque / alpha-test cua the gioi 3D
//      (VB, IB, world matrix, texture...) trong ban kinh MaxDistance.
//   3. Den draw 2D dau tien (HUD/sprite) hoac EndScene:
//        a) Render lai cac draw do tu goc nhin mat troi vao shadow map (R32F, NxN)
//        b) Render lai cac draw do lan nua len man hinh, doc shadow map, lay mau
//           PCF (lam nhoe) roi NHAN toi mau (blend DEST*SRC). Ngoai MaxDistance -> khong co bong.
//   4. Khoi phuc toan bo state bang state block.
//
//  Build (Visual Studio, x86 / Win32, C++14):
//     cl /LD /O2 /MT /EHsc ShadowMapping.cpp /Fe:ShadowMapping.asi user32.lib
//  Build (MinGW-w64 i686):
//     i686-w64-mingw32-g++ -shared -O2 -static -static-libgcc -static-libstdc++ \
//         -o ShadowMapping.asi ShadowMapping.cpp -luser32
//  Cai dat: chep ShadowMapping.asi + ShadowMapping.ini vao thu muc game (can ASI loader).
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <d3d9.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cstring>
#include <vector>
#include <map>

// ----------------------------------------------------------------------------
//  Config
// ----------------------------------------------------------------------------
struct Config {
    bool  enabled      = true;
    int   mapSize      = 128;      // do phan giai shadow map (px)
    float maxDist      = 50.0f;    // ngoai khoang cach nay khong co bong
    float fadeFrac     = 0.25f;    // bong mo dan trong 25% cuoi truoc maxDist
    float blur         = 1.5f;     // do nhoe (don vi texel), 0 = bong cung
    float darkness     = 0.60f;    // do dam cua bong 0..1
    float tint[3]      = { 0.40f, 0.43f, 0.52f };
    float depthBias    = 1.0f;     // met
    float zBias        = 0.00005f; // bias z khi ve lai receiver
    float casterPad    = 40.0f;    // cho phep vat the co tam cach xa them de do bong
    float receiverPad  = 40.0f;
    float casterHeight = 80.0f;    // chieu cao vat the toi da (de dat near-plane cua den)
    int   maxCasters   = 2500;
    int   maxReceivers = 3500;
    float dayStart     = 6.0f;
    float dayEnd       = 20.0f;
    float sunMaxElev   = 65.0f;    // do
    float minSunElev   = 12.0f;    // do, thap hon thi tat bong
    float sunAzimuth   = 0.0f;     // do, xoay huong mat troi
    int   toggleKey    = 118;      // F7, 0 = tat
    bool  log          = true;
} g_cfg;

static char g_iniPath[MAX_PATH], g_logPath[MAX_PATH];

static void Log(const char* fmt, ...) {
    if (!g_cfg.log) return;
    FILE* f = fopen(g_logPath, "a");
    if (!f) return;
    va_list a; va_start(a, fmt); vfprintf(f, fmt, a); va_end(a);
    fputc('\n', f); fclose(f);
}

static float RdF(const char* k, float d) {
    char def[64], b[64];
    sprintf(def, "%g", d);
    GetPrivateProfileStringA("Shadows", k, def, b, 64, g_iniPath);
    return (float)atof(b);
}
static int RdI(const char* k, int d) { return (int)GetPrivateProfileIntA("Shadows", k, d, g_iniPath); }
static float Clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static float Saturate(float v) { return Clampf(v, 0.f, 1.f); }

static void LoadConfig(HMODULE self) {
    GetModuleFileNameA(self, g_iniPath, MAX_PATH);
    strcpy(g_logPath, g_iniPath);
    char* dot = strrchr(g_iniPath, '.'); if (dot) strcpy(dot, ".ini");
    dot = strrchr(g_logPath, '.');       if (dot) strcpy(dot, ".log");
    { FILE* f = fopen(g_logPath, "w"); if (f) fclose(f); }

    g_cfg.enabled      = RdI("Enabled", 1) != 0;
    g_cfg.mapSize      = RdI("ShadowMapSize", 128);
    g_cfg.maxDist      = RdF("MaxDistance", 50.f);
    g_cfg.fadeFrac     = RdF("FadeFraction", 0.25f);
    g_cfg.blur         = RdF("Blur", 1.5f);
    g_cfg.darkness     = RdF("Darkness", 0.60f);
    g_cfg.tint[0]      = RdI("TintR", 102) / 255.f;
    g_cfg.tint[1]      = RdI("TintG", 110) / 255.f;
    g_cfg.tint[2]      = RdI("TintB", 133) / 255.f;
    g_cfg.depthBias    = RdF("DepthBias", 1.0f);
    g_cfg.zBias        = RdF("ZBias", 0.00005f);
    g_cfg.casterPad    = RdF("CasterPadding", 40.f);
    g_cfg.receiverPad  = RdF("ReceiverPadding", 40.f);
    g_cfg.casterHeight = RdF("CasterHeight", 80.f);
    g_cfg.maxCasters   = RdI("MaxCasters", 2500);
    g_cfg.maxReceivers = RdI("MaxReceivers", 3500);
    g_cfg.dayStart     = RdF("DayStartHour", 6.f);
    g_cfg.dayEnd       = RdF("DayEndHour", 20.f);
    g_cfg.sunMaxElev   = RdF("SunMaxElevation", 65.f);
    g_cfg.minSunElev   = RdF("MinSunElevation", 12.f);
    g_cfg.sunAzimuth   = RdF("SunAzimuthOffset", 0.f);
    g_cfg.toggleKey    = RdI("ToggleKey", 118);
    g_cfg.log          = RdI("Log", 1) != 0;

    if (g_cfg.mapSize < 32) g_cfg.mapSize = 32;
    if (g_cfg.mapSize > 4096) g_cfg.mapSize = 4096;
    g_cfg.maxDist  = Clampf(g_cfg.maxDist, 5.f, 400.f);
    g_cfg.blur     = Clampf(g_cfg.blur, 0.f, 4.f);
    g_cfg.darkness = Saturate(g_cfg.darkness);
    g_cfg.fadeFrac = Clampf(g_cfg.fadeFrac, 0.01f, 1.f);
}

// ----------------------------------------------------------------------------
//  Math (row-vector convention, left-handed, giong D3D9)
// ----------------------------------------------------------------------------
struct V3 { float x, y, z; };
struct Mat { float m[4][4]; };
static const float PI = 3.14159265358979f;

static V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
static V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
static V3 operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
static float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
static float Len(V3 a) { return sqrtf(Dot(a, a)); }
static V3 Norm(V3 a) { float l = Len(a); return l > 1e-8f ? a * (1.f / l) : V3{ 0, 0, 1 }; }

static Mat Mul(const Mat& a, const Mat& b) {
    Mat r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
    return r;
}
static Mat LookAtLH(V3 eye, V3 at, V3 up) {
    V3 z = Norm(at - eye), x = Norm(Cross(up, z)), y = Cross(z, x);
    Mat r = {};
    r.m[0][0] = x.x; r.m[0][1] = y.x; r.m[0][2] = z.x;
    r.m[1][0] = x.y; r.m[1][1] = y.y; r.m[1][2] = z.y;
    r.m[2][0] = x.z; r.m[2][1] = y.z; r.m[2][2] = z.z;
    r.m[3][0] = -Dot(x, eye); r.m[3][1] = -Dot(y, eye); r.m[3][2] = -Dot(z, eye); r.m[3][3] = 1.f;
    return r;
}
static Mat OrthoLH(float w, float h, float zn, float zf) {
    Mat r = {};
    r.m[0][0] = 2.f / w; r.m[1][1] = 2.f / h;
    r.m[2][2] = 1.f / (zf - zn); r.m[3][2] = -zn / (zf - zn); r.m[3][3] = 1.f;
    return r;
}
static Mat Identity() { Mat r = {}; r.m[0][0] = r.m[1][1] = r.m[2][2] = r.m[3][3] = 1.f; return r; }
static V3 CamFromView(const Mat& v) {
    float t0 = v.m[3][0], t1 = v.m[3][1], t2 = v.m[3][2];
    return { -(t0 * v.m[0][0] + t1 * v.m[0][1] + t2 * v.m[0][2]),
             -(t0 * v.m[1][0] + t1 * v.m[1][1] + t2 * v.m[1][2]),
             -(t0 * v.m[2][0] + t1 * v.m[2][1] + t2 * v.m[2][2]) };
}

// ----------------------------------------------------------------------------
//  HLSL
// ----------------------------------------------------------------------------
static const char* HLSL = R"HLSL(
#pragma pack_matrix(row_major)
float4x4 gWorld    : register(c0);
float4x4 gLightVP  : register(c4);
float4x4 gViewProj : register(c8);
float4   gVMisc    : register(c13);   // x = zBias

sampler2D gTex     : register(s0);
sampler2D gShadow  : register(s1);
float4 gPAlpha  : register(c16);      // x = alpha ref (-1 = khong test)
float4 gPParams : register(c17);      // x darkness, y 1/size, z bias(norm), w blur
float4 gPCam    : register(c18);      // xyz camera, w maxDist
float4 gPTint   : register(c19);      // rgb tint, a fadeFraction
float4 gPMisc   : register(c20);      // x sunFade

struct VIn {
    float3 pos : POSITION;
#if HAS_UV
    float2 uv  : TEXCOORD0;
#endif
};

// ---------------- Caster ----------------
struct COut {
    float4 pos   : POSITION;
    float  depth : TEXCOORD1;
#if HAS_UV
    float2 uv    : TEXCOORD0;
#endif
};
struct CIn {
    float  depth : TEXCOORD1;
#if HAS_UV
    float2 uv    : TEXCOORD0;
#endif
};
COut CasterVS(VIn i) {
    COut o;
    float4 wp = mul(float4(i.pos, 1), gWorld);
    o.pos = mul(wp, gLightVP);
    o.depth = o.pos.z;
#if HAS_UV
    o.uv = i.uv;
#endif
    return o;
}
float4 CasterPS(CIn i) : COLOR {
#if HAS_UV
    clip(tex2D(gTex, i.uv).a - gPAlpha.x);
#endif
    return float4(i.depth, 0, 0, 1);
}

// ---------------- Receiver ----------------
struct ROut {
    float4 pos  : POSITION;
    float4 lpos : TEXCOORD1;
    float3 wpos : TEXCOORD2;
#if HAS_UV
    float2 uv   : TEXCOORD0;
#endif
};
struct RIn {
    float4 lpos : TEXCOORD1;
    float3 wpos : TEXCOORD2;
#if HAS_UV
    float2 uv   : TEXCOORD0;
#endif
};
ROut ReceiverVS(VIn i) {
    ROut o;
    float4 wp = mul(float4(i.pos, 1), gWorld);
    o.pos = mul(wp, gViewProj);
    o.pos.z -= gVMisc.x * o.pos.w;
    o.lpos = mul(wp, gLightVP);
    o.wpos = wp.xyz;
#if HAS_UV
    o.uv = i.uv;
#endif
    return o;
}
float4 ReceiverPS(RIn i) : COLOR {
#if HAS_UV
    clip(tex2D(gTex, i.uv).a - gPAlpha.x);
#endif
    float d = distance(i.wpos, gPCam.xyz);
    float fade = saturate((gPCam.w - d) / max(gPCam.w * gPTint.a, 0.001));
    float2 suv = float2(i.lpos.x * 0.5 + 0.5, -i.lpos.y * 0.5 + 0.5);
    float zr = i.lpos.z - gPParams.z;
    float occ = 0;
    float wsum = 0;
    [unroll] for (int y = -2; y <= 2; y++) {
        [unroll] for (int x = -2; x <= 2; x++) {
            float w = (float)((3 - abs(x)) * (3 - abs(y)));
            float2 o = float2(x, y) * gPParams.w * gPParams.y;
            float s = tex2Dlod(gShadow, float4(suv + o, 0, 0)).r;
            occ += w * (zr > s ? 1.0 : 0.0);
            wsum += w;
        }
    }
    occ /= wsum;
    float2 e = abs(i.lpos.xy);
    occ *= (e.x < 1.0 && e.y < 1.0 && i.lpos.z < 1.0) ? 1.0 : 0.0;
    float k = occ * gPParams.x * fade * gPMisc.x;
    return float4(lerp(float3(1, 1, 1), gPTint.rgb, k), 1);
}
)HLSL";

struct IBlob : public IUnknown {
    virtual LPVOID  STDMETHODCALLTYPE GetBufferPointer() = 0;
    virtual SIZE_T  STDMETHODCALLTYPE GetBufferSize() = 0;
};
struct ShaderMacro { LPCSTR Name; LPCSTR Definition; };
typedef HRESULT(WINAPI* PFN_D3DCompile)(LPCVOID, SIZE_T, LPCSTR, const ShaderMacro*, void*, LPCSTR, LPCSTR, UINT, UINT, IBlob**, IBlob**);
static PFN_D3DCompile g_D3DCompile = nullptr;

// ----------------------------------------------------------------------------
//  State
// ----------------------------------------------------------------------------
struct DeclInfo { IDirect3DVertexDeclaration9* decl; bool valid; bool hasUV; };
struct DrawCall {
    Mat world;
    IDirect3DVertexBuffer9* vb; UINT vbOff, stride;
    IDirect3DIndexBuffer9* ib;
    IDirect3DVertexDeclaration9* decl;
    IDirect3DBaseTexture9* tex;
    D3DPRIMITIVETYPE type; INT baseVertex; UINT minIdx, numVerts, startIdx, primCount, startVertex;
    bool indexed, hasUV, alphaTest; DWORD alphaRef, cull; float dist;
};

static IDirect3DDevice9* g_dev = nullptr;
static bool g_active = false;      // hooks da cai
static bool g_enabled = true;      // bat/tat bang phim
static bool g_inReplay = false;
static bool g_frameDone = false;
static bool g_failed = false;
static bool g_haveMain = false;
static int  g_frame = 0;
// thong ke chan doan: 0 draw3D,1 vs,2 rt,3 z,4 blend,5 type,6 novb,7 proj,8 dist,9 decl,10 ok | 11 apply ok,12 no-calls,13 ban dem,14 loi tai nguyen,15 tat/no-main
static unsigned g_stat[16];

static DWORD g_rs[256];
static Mat g_world = Identity(), g_view = Identity(), g_proj = Identity();
static Mat g_mainView = Identity(), g_mainProj = Identity();
static IDirect3DVertexBuffer9* g_vb = nullptr; static UINT g_vbOff = 0, g_vbStride = 0;
static IDirect3DIndexBuffer9* g_ib = nullptr;
static IDirect3DVertexDeclaration9* g_decl = nullptr;
static DWORD g_fvf = 0;
static IDirect3DVertexShader9* g_vs = nullptr;
static IDirect3DBaseTexture9* g_tex0 = nullptr;
static IDirect3DSurface9* g_rt0 = nullptr;
static IDirect3DSurface9* g_bb = nullptr;

static std::vector<DrawCall> g_calls;
static std::map<IDirect3DVertexDeclaration9*, DeclInfo> g_declCache;
static std::map<DWORD, DeclInfo> g_fvfCache;

// resources
static IDirect3DTexture9* g_shadowTex = nullptr;
static IDirect3DSurface9* g_shadowSurf = nullptr;
static IDirect3DSurface9* g_shadowDS = nullptr;
static IDirect3DStateBlock9* g_sb = nullptr;
static IDirect3DVertexShader9* g_casterVS[2] = {}; static IDirect3DPixelShader9* g_casterPS[2] = {};
static IDirect3DVertexShader9* g_recvVS[2] = {};   static IDirect3DPixelShader9* g_recvPS[2] = {};
static int g_mapSizeUsed = 0;

// originals
typedef HRESULT(__stdcall* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
typedef HRESULT(__stdcall* Present_t)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT(__stdcall* EndScene_t)(IDirect3DDevice9*);
typedef HRESULT(__stdcall* SetRT_t)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
typedef HRESULT(__stdcall* SetTransform_t)(IDirect3DDevice9*, D3DTRANSFORMSTATETYPE, const D3DMATRIX*);
typedef HRESULT(__stdcall* SetRS_t)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
typedef HRESULT(__stdcall* SetTexture_t)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
typedef HRESULT(__stdcall* DP_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
typedef HRESULT(__stdcall* DIP_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
typedef HRESULT(__stdcall* DPUP_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
typedef HRESULT(__stdcall* DIPUP_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
typedef HRESULT(__stdcall* SetDecl_t)(IDirect3DDevice9*, IDirect3DVertexDeclaration9*);
typedef HRESULT(__stdcall* SetFVF_t)(IDirect3DDevice9*, DWORD);
typedef HRESULT(__stdcall* SetVS_t)(IDirect3DDevice9*, IDirect3DVertexShader9*);
typedef HRESULT(__stdcall* SetStream_t)(IDirect3DDevice9*, UINT, IDirect3DVertexBuffer9*, UINT, UINT);
typedef HRESULT(__stdcall* SetIndices_t)(IDirect3DDevice9*, IDirect3DIndexBuffer9*);

static Reset_t O_Reset; static Present_t O_Present; static EndScene_t O_EndScene;
static SetRT_t O_SetRT; static SetTransform_t O_SetTransform; static SetRS_t O_SetRS;
static SetTexture_t O_SetTexture; static DP_t O_DP; static DIP_t O_DIP; static DPUP_t O_DPUP; static DIPUP_t O_DIPUP;
static SetDecl_t O_SetDecl; static SetFVF_t O_SetFVF; static SetVS_t O_SetVS;
static SetStream_t O_SetStream; static SetIndices_t O_SetIndices;

template <class T> static void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

// ----------------------------------------------------------------------------
//  Helpers
// ----------------------------------------------------------------------------
static void ClearCalls() {
    for (auto& c : g_calls) {
        if (c.vb) c.vb->Release();
        if (c.ib) c.ib->Release();
        if (c.tex) c.tex->Release();
    }
    g_calls.clear();
}

static void ReleaseTargets() {
    SafeRelease(g_shadowSurf); SafeRelease(g_shadowTex); SafeRelease(g_shadowDS); SafeRelease(g_sb);
    g_mapSizeUsed = 0;
}

static void ReacquireBackBuffer(IDirect3DDevice9* d) {
    IDirect3DSurface9* bb = nullptr;
    if (SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) { g_bb = bb; bb->Release(); g_rt0 = g_bb; }
}

static IBlob* Compile(const char* entry, const char* target, int hasUV) {
    ShaderMacro mac[2] = { { "HAS_UV", hasUV ? "1" : "0" }, { nullptr, nullptr } };
    IBlob *code = nullptr, *err = nullptr;
    HRESULT hr = g_D3DCompile(HLSL, strlen(HLSL), "ShadowMapping.hlsl", mac, nullptr, entry, target, 0, 0, &code, &err);
    if (FAILED(hr) || !code) {
        Log("Shader compile FAILED (%s, uv=%d): %s", entry, hasUV, err ? (const char*)err->GetBufferPointer() : "?");
        if (err) err->Release();
        return nullptr;
    }
    if (err) err->Release();
    return code;
}

static bool CreateShaders(IDirect3DDevice9* d) {
    if (!g_D3DCompile) {
        HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
        if (!m) m = LoadLibraryA("d3dcompiler_43.dll");
        if (!m) { Log("Khong tim thay d3dcompiler_47.dll / d3dcompiler_43.dll"); return false; }
        g_D3DCompile = (PFN_D3DCompile)GetProcAddress(m, "D3DCompile");
        if (!g_D3DCompile) { Log("Khong co ham D3DCompile"); return false; }
    }
    for (int uv = 0; uv < 2; uv++) {
        IBlob* b;
        if (!(b = Compile("CasterVS", "vs_3_0", uv))) return false;
        HRESULT h1 = d->CreateVertexShader((const DWORD*)b->GetBufferPointer(), &g_casterVS[uv]); b->Release();
        if (!(b = Compile("CasterPS", "ps_3_0", uv))) return false;
        HRESULT h2 = d->CreatePixelShader((const DWORD*)b->GetBufferPointer(), &g_casterPS[uv]); b->Release();
        if (!(b = Compile("ReceiverVS", "vs_3_0", uv))) return false;
        HRESULT h3 = d->CreateVertexShader((const DWORD*)b->GetBufferPointer(), &g_recvVS[uv]); b->Release();
        if (!(b = Compile("ReceiverPS", "ps_3_0", uv))) return false;
        HRESULT h4 = d->CreatePixelShader((const DWORD*)b->GetBufferPointer(), &g_recvPS[uv]); b->Release();
        if (FAILED(h1) || FAILED(h2) || FAILED(h3) || FAILED(h4)) { Log("CreateShader that bai (uv=%d)", uv); return false; }
    }
    Log("Shaders OK");
    return true;
}

static bool EnsureResources(IDirect3DDevice9* d) {
    if (g_failed) return false;
    if (!g_casterVS[0] && !CreateShaders(d)) { g_failed = true; return false; }
    if (!g_shadowTex || g_mapSizeUsed != g_cfg.mapSize) {
        SafeRelease(g_shadowSurf); SafeRelease(g_shadowTex); SafeRelease(g_shadowDS);
        UINT s = (UINT)g_cfg.mapSize;
        HRESULT hr = d->CreateTexture(s, s, 1, D3DUSAGE_RENDERTARGET, D3DFMT_R32F, D3DPOOL_DEFAULT, &g_shadowTex, nullptr);
        if (FAILED(hr)) hr = d->CreateTexture(s, s, 1, D3DUSAGE_RENDERTARGET, D3DFMT_R16F, D3DPOOL_DEFAULT, &g_shadowTex, nullptr);
        if (FAILED(hr)) { Log("Khong tao duoc shadow RT (R32F/R16F) hr=0x%08X", (unsigned)hr); g_failed = true; return false; }
        g_shadowTex->GetSurfaceLevel(0, &g_shadowSurf);
        hr = d->CreateDepthStencilSurface(s, s, D3DFMT_D24X8, D3DMULTISAMPLE_NONE, 0, TRUE, &g_shadowDS, nullptr);
        if (FAILED(hr)) hr = d->CreateDepthStencilSurface(s, s, D3DFMT_D16, D3DMULTISAMPLE_NONE, 0, TRUE, &g_shadowDS, nullptr);
        if (FAILED(hr) || !g_shadowSurf) { Log("Khong tao duoc shadow depth surface"); g_failed = true; return false; }
        g_mapSizeUsed = g_cfg.mapSize;
        Log("Shadow map %dx%d OK", g_cfg.mapSize, g_cfg.mapSize);
    }
    if (!g_sb) {
        if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_sb))) { Log("CreateStateBlock that bai"); g_failed = true; return false; }
    }
    return true;
}

// ----------------------------------------------------------------------------
//  Vertex declaration info
// ----------------------------------------------------------------------------
static void ParseDecl(IDirect3DVertexDeclaration9* decl, DeclInfo& di) {
    di.decl = decl; di.valid = false; di.hasUV = false;
    D3DVERTEXELEMENT9 el[MAXD3DDECLLENGTH + 1]; UINT n = 0;
    if (FAILED(decl->GetDeclaration(nullptr, &n)) || n > MAXD3DDECLLENGTH + 1) return;
    if (FAILED(decl->GetDeclaration(el, &n))) return;
    for (UINT i = 0; i < n && el[i].Stream != 0xFF; i++) {
        if (el[i].Stream != 0) continue;
        if (el[i].Usage == D3DDECLUSAGE_POSITION && el[i].UsageIndex == 0 && el[i].Type == D3DDECLTYPE_FLOAT3) di.valid = true;
        if (el[i].Usage == D3DDECLUSAGE_TEXCOORD && el[i].UsageIndex == 0 && el[i].Type == D3DDECLTYPE_FLOAT2) di.hasUV = true;
    }
}

static DeclInfo* GetDeclInfo(IDirect3DDevice9* d) {
    if (g_decl) {
        auto it = g_declCache.find(g_decl);
        if (it != g_declCache.end()) return &it->second;
        g_decl->AddRef();  // giu song de con tro khong bi tai su dung
        DeclInfo di; ParseDecl(g_decl, di);
        return &(g_declCache[g_decl] = di);
    }
    DWORD fvf = g_fvf;
    if (!fvf) return nullptr;
    auto it = g_fvfCache.find(fvf);
    if (it != g_fvfCache.end()) return &it->second;
    DeclInfo di = { nullptr, false, false };
    if ((fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZ) {
        D3DVERTEXELEMENT9 el[4]; int k = 0; WORD off = 12;
        el[k++] = { 0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 };
        if (fvf & D3DFVF_NORMAL)   off += 12;
        if (fvf & D3DFVF_PSIZE)    off += 4;
        if (fvf & D3DFVF_DIFFUSE)  off += 4;
        if (fvf & D3DFVF_SPECULAR) off += 4;
        DWORD tc = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
        if (tc >= 1 && ((fvf >> 16) & 3) == 0) {
            el[k++] = { 0, off, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 };
            di.hasUV = true;
        }
        el[k++] = { 0xFF, 0, D3DDECLTYPE_UNUSED, 0, 0, 0 };
        IDirect3DVertexDeclaration9* nd = nullptr;
        if (SUCCEEDED(d->CreateVertexDeclaration(el, &nd))) { di.decl = nd; di.valid = true; }
    }
    return &(g_fvfCache[fvf] = di);
}

// ----------------------------------------------------------------------------
//  Sun
// ----------------------------------------------------------------------------
static bool ComputeSun(V3& toSun, float& fade) {
    int h = *(volatile BYTE*)0xB70153;   // CClock::ms_nGameClockHours
    int m = *(volatile BYTE*)0xB70152;   // CClock::ms_nGameClockMinutes
    float hour = (h < 24 && m < 60) ? (h + m / 60.f) : 12.f;
    float t = (hour - g_cfg.dayStart) / (g_cfg.dayEnd - g_cfg.dayStart);
    if (t <= 0.f || t >= 1.f) return false;
    float elev = sinf(t * PI) * g_cfg.sunMaxElev;
    if (elev <= g_cfg.minSunElev) return false;
    fade = Saturate((elev - g_cfg.minSunElev) / 6.f);
    float e = elev * PI / 180.f, a = t * PI + g_cfg.sunAzimuth * PI / 180.f;
    toSun = { cosf(e) * cosf(a), -cosf(e) * sinf(a), sinf(e) };   // trua -> mat troi o phia nam (-Y)
    return true;
}

// ----------------------------------------------------------------------------
//  Shadow passes
// ----------------------------------------------------------------------------
static void CommonStates(IDirect3DDevice9* d) {
    d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    d->SetRenderState(D3DRS_ZENABLE, TRUE);
    d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_DEPTHBIAS, 0);
    d->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, 0);
    d->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    d->SetRenderState(D3DRS_LIGHTING, FALSE);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
}

static void DrawOne(IDirect3DDevice9* d, const DrawCall& c) {
    d->SetVertexShaderConstantF(0, &c.world.m[0][0], 4);
    d->SetVertexDeclaration(c.decl);
    d->SetStreamSource(0, c.vb, c.vbOff, c.stride);
    if (c.indexed) {
        d->SetIndices(c.ib);
        d->DrawIndexedPrimitive(c.type, c.baseVertex, c.minIdx, c.numVerts, c.startIdx, c.primCount);
    } else {
        d->DrawPrimitive(c.type, c.startVertex, c.primCount);
    }
}

static void ApplyShadows(IDirect3DDevice9* d) {
    g_frameDone = true;
    if (g_calls.empty()) { g_stat[12]++; return; }
    if (!g_enabled || !g_haveMain) { g_stat[15]++; return; }
    V3 toSun; float sunFade;
    if (!ComputeSun(toSun, sunFade)) { g_stat[13]++; return; }          // ban dem / binh minh: khong ve bong
    if (!EnsureResources(d)) { g_stat[14]++; return; }

    const float R = g_cfg.maxDist;
    const float size = (float)g_cfg.mapSize;
    V3 cam = CamFromView(g_mainView);

    // --- ma tran den (ortho, bam texel de khong bi nhap nhay khi di chuyen) ---
    V3 L = toSun * -1.f;
    V3 up = fabsf(L.z) > 0.99f ? V3{ 0, 1, 0 } : V3{ 0, 0, 1 };
    V3 xa = Norm(Cross(up, L)), ya = Cross(L, xa);
    float texel = 2.f * R / size;
    float cx = Dot(cam, xa), cy = Dot(cam, ya);
    float sx = floorf(cx / texel + 0.5f) * texel, sy = floorf(cy / texel + 0.5f) * texel;
    V3 center = cam + xa * (sx - cx) + ya * (sy - cy);
    float back = R + g_cfg.casterPad + g_cfg.casterHeight, front = R + 30.f;
    V3 eye = center - L * back;
    Mat lvp = Mul(LookAtLH(eye, eye + L, up), OrthoLH(2.f * R, 2.f * R, 0.f, back + front));
    Mat vp = Mul(g_mainView, g_mainProj);

    // --- luu state ---
    g_inReplay = true;
    g_sb->Capture();
    IDirect3DSurface9 *oldRT = nullptr, *oldDS = nullptr;
    D3DVIEWPORT9 oldVP;
    d->GetRenderTarget(0, &oldRT);
    d->GetDepthStencilSurface(&oldDS);
    d->GetViewport(&oldVP);

    const float casterMax = R + g_cfg.casterPad;
    int nCasters = 0, nRecv = 0;

    // ================= Pass A: shadow map =================
    d->SetRenderTarget(0, g_shadowSurf);
    d->SetDepthStencilSurface(g_shadowDS);
    D3DVIEWPORT9 vpS = { 0, 0, (DWORD)g_cfg.mapSize, (DWORD)g_cfg.mapSize, 0.f, 1.f };
    d->SetViewport(&vpS);
    d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFFFFFFFF, 1.0f, 0);
    CommonStates(d);
    d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
    d->SetVertexShaderConstantF(4, &lvp.m[0][0], 4);
    int curUV = -1;
    for (const DrawCall& c : g_calls) {
        if (c.dist > casterMax) continue;
        if (nCasters >= g_cfg.maxCasters) break;
        int uv = c.hasUV ? 1 : 0;
        if (uv != curUV) { d->SetVertexShader(g_casterVS[uv]); d->SetPixelShader(g_casterPS[uv]); curUV = uv; }
        float pa[4] = { c.alphaTest ? (float)c.alphaRef / 255.f : -1.f, 0, 0, 0 };
        d->SetPixelShaderConstantF(16, pa, 1);
        d->SetTexture(0, c.hasUV ? c.tex : nullptr);
        DrawOne(d, c);
        nCasters++;
    }

    // ================= Pass B: ap bong len man hinh =================
    d->SetRenderTarget(0, oldRT);
    d->SetDepthStencilSurface(oldDS);
    d->SetViewport(&oldVP);
    CommonStates(d);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    d->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    d->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    d->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    d->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    d->SetTexture(1, g_shadowTex);

    float zf = back + front;
    d->SetVertexShaderConstantF(4, &lvp.m[0][0], 4);
    d->SetVertexShaderConstantF(8, &vp.m[0][0], 4);
    float vmisc[4] = { g_cfg.zBias, 0, 0, 0 };
    d->SetVertexShaderConstantF(13, vmisc, 1);
    float pParams[4] = { g_cfg.darkness, 1.f / size, g_cfg.depthBias / zf, g_cfg.blur };
    float pCam[4]    = { cam.x, cam.y, cam.z, R };
    float pTint[4]   = { g_cfg.tint[0], g_cfg.tint[1], g_cfg.tint[2], g_cfg.fadeFrac };
    float pMisc[4]   = { sunFade, 0, 0, 0 };
    d->SetPixelShaderConstantF(17, pParams, 1);
    d->SetPixelShaderConstantF(18, pCam, 1);
    d->SetPixelShaderConstantF(19, pTint, 1);
    d->SetPixelShaderConstantF(20, pMisc, 1);

    curUV = -1;
    DWORD curCull = 0xFFFFFFFF;
    for (const DrawCall& c : g_calls) {
        if (nRecv >= g_cfg.maxReceivers) break;
        int uv = c.hasUV ? 1 : 0;
        if (uv != curUV) { d->SetVertexShader(g_recvVS[uv]); d->SetPixelShader(g_recvPS[uv]); curUV = uv; }
        if (c.cull != curCull) { d->SetRenderState(D3DRS_CULLMODE, c.cull); curCull = c.cull; }
        float pa[4] = { c.alphaTest ? (float)c.alphaRef / 255.f : -1.f, 0, 0, 0 };
        d->SetPixelShaderConstantF(16, pa, 1);
        d->SetTexture(0, c.hasUV ? c.tex : nullptr);
        DrawOne(d, c);
        nRecv++;
    }

    // --- khoi phuc ---
    d->SetTexture(1, nullptr);
    g_sb->Apply();
    SafeRelease(oldRT); SafeRelease(oldDS);
    g_inReplay = false;
    g_stat[11]++;

    if (g_frame == 300 || g_frame == 3000)
        Log("frame %d: captured=%d casters=%d receivers=%d sunFade=%.2f", g_frame, (int)g_calls.size(), nCasters, nRecv, sunFade);
}

// ----------------------------------------------------------------------------
//  Draw capture
// ----------------------------------------------------------------------------
static void On2D(IDirect3DDevice9* d) {
    if (!g_frameDone && !g_calls.empty()) ApplyShadows(d);
}

static void OnDraw(IDirect3DDevice9* d, bool indexed, D3DPRIMITIVETYPE type, INT baseVertex, UINT minIdx, UINT numVerts,
                   UINT startIdx, UINT primCount, UINT startVertex) {
    if (g_inReplay || !g_active) return;
    if (!g_decl && (g_fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW) { On2D(d); return; }
    if (!g_enabled || g_frameDone || g_failed) return;
    g_stat[0]++;
    if (g_vs) { g_stat[1]++; return; }                    // skinned/shader pipeline: bo qua
    if (g_rt0 != g_bb) { g_stat[2]++; return; }           // chi capture khi dang ve len backbuffer
    if (!g_rs[D3DRS_ZENABLE] || !g_rs[D3DRS_ZWRITEENABLE]) { g_stat[3]++; return; }
    bool at = g_rs[D3DRS_ALPHATESTENABLE] != 0;
    if (g_rs[D3DRS_ALPHABLENDENABLE] && !at) { g_stat[4]++; return; }     // kinh, particle...
    if (type != D3DPT_TRIANGLELIST && type != D3DPT_TRIANGLESTRIP) { g_stat[5]++; return; }
    if (!g_vb || (indexed && !g_ib)) { g_stat[6]++; return; }
    if ((int)g_calls.size() >= g_cfg.maxReceivers) return;
    if (fabsf(g_proj.m[3][3]) > 0.001f) { g_stat[7]++; return; }           // khong phai phoi canh
    V3 cam = CamFromView(g_view);
    V3 wp = { g_world.m[3][0], g_world.m[3][1], g_world.m[3][2] };
    float dist = Len(wp - cam);
    float lim = g_cfg.maxDist + (g_cfg.casterPad > g_cfg.receiverPad ? g_cfg.casterPad : g_cfg.receiverPad);
    if (dist > lim) { g_stat[8]++; return; }
    DeclInfo* di = GetDeclInfo(d);
    if (!di || !di->valid || !di->decl) { g_stat[9]++; return; }

    DrawCall c = {};
    c.world = g_world;
    c.vb = g_vb; c.vbOff = g_vbOff; c.stride = g_vbStride; c.vb->AddRef();
    c.ib = indexed ? g_ib : nullptr; if (c.ib) c.ib->AddRef();
    c.decl = di->decl;
    c.hasUV = di->hasUV;
    c.alphaTest = at; c.alphaRef = g_rs[D3DRS_ALPHAREF];
    c.tex = nullptr;
    if (di->hasUV && at && g_tex0 && g_tex0->GetType() == D3DRTYPE_TEXTURE) { c.tex = g_tex0; c.tex->AddRef(); }
    if (di->hasUV && at && !c.tex) c.alphaTest = false;
    c.type = type; c.baseVertex = baseVertex; c.minIdx = minIdx; c.numVerts = numVerts;
    c.startIdx = startIdx; c.primCount = primCount; c.startVertex = startVertex; c.indexed = indexed;
    c.cull = g_rs[D3DRS_CULLMODE]; c.dist = dist;
    g_calls.push_back(c);
    g_stat[10]++;
    g_mainView = g_view; g_mainProj = g_proj; g_haveMain = true;
}

// ----------------------------------------------------------------------------
//  Hooks
// ----------------------------------------------------------------------------
static HRESULT __stdcall H_SetRS(IDirect3DDevice9* d, D3DRENDERSTATETYPE s, DWORD v) {
    if (!g_inReplay && (UINT)s < 256) g_rs[s] = v;
    return O_SetRS(d, s, v);
}
static HRESULT __stdcall H_SetTransform(IDirect3DDevice9* d, D3DTRANSFORMSTATETYPE s, const D3DMATRIX* m) {
    if (!g_inReplay && m) {
        if (s == D3DTS_WORLD) memcpy(&g_world, m, 64);
        else if (s == D3DTS_VIEW) memcpy(&g_view, m, 64);
        else if (s == D3DTS_PROJECTION) memcpy(&g_proj, m, 64);
    }
    return O_SetTransform(d, s, m);
}
static HRESULT __stdcall H_SetTexture(IDirect3DDevice9* d, DWORD st, IDirect3DBaseTexture9* t) {
    if (!g_inReplay && st == 0) g_tex0 = t;
    return O_SetTexture(d, st, t);
}
static HRESULT __stdcall H_SetStream(IDirect3DDevice9* d, UINT st, IDirect3DVertexBuffer9* vb, UINT off, UINT stride) {
    if (!g_inReplay && st == 0) { g_vb = vb; g_vbOff = off; g_vbStride = stride; }
    return O_SetStream(d, st, vb, off, stride);
}
static HRESULT __stdcall H_SetIndices(IDirect3DDevice9* d, IDirect3DIndexBuffer9* ib) {
    if (!g_inReplay) g_ib = ib;
    return O_SetIndices(d, ib);
}
static HRESULT __stdcall H_SetDecl(IDirect3DDevice9* d, IDirect3DVertexDeclaration9* decl) {
    if (!g_inReplay) { g_decl = decl; if (decl) g_fvf = 0; }
    return O_SetDecl(d, decl);
}
static HRESULT __stdcall H_SetFVF(IDirect3DDevice9* d, DWORD fvf) {
    if (!g_inReplay) { g_fvf = fvf; if (fvf) g_decl = nullptr; }
    return O_SetFVF(d, fvf);
}
static HRESULT __stdcall H_SetVS(IDirect3DDevice9* d, IDirect3DVertexShader9* vs) {
    if (!g_inReplay) g_vs = vs;
    return O_SetVS(d, vs);
}
static HRESULT __stdcall H_SetRT(IDirect3DDevice9* d, DWORD idx, IDirect3DSurface9* s) {
    if (!g_inReplay && idx == 0) g_rt0 = s;
    return O_SetRT(d, idx, s);
}
static HRESULT __stdcall H_DP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT sv, UINT pc) {
    OnDraw(d, false, t, 0, 0, 0, 0, pc, sv);
    return O_DP(d, t, sv, pc);
}
static HRESULT __stdcall H_DIP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT bv, UINT mi, UINT nv, UINT si, UINT pc) {
    OnDraw(d, true, t, bv, mi, nv, si, pc, 0);
    return O_DIP(d, t, bv, mi, nv, si, pc);
}
static HRESULT __stdcall H_DPUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT pc, const void* v, UINT st) {
    if (!g_inReplay && g_active) { if (!g_decl && (g_fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW) On2D(d); g_vb = nullptr; }
    return O_DPUP(d, t, pc, v, st);
}
static HRESULT __stdcall H_DIPUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT mi, UINT nv, UINT pc, const void* idx,
                                 D3DFORMAT f, const void* v, UINT st) {
    if (!g_inReplay && g_active) { if (!g_decl && (g_fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW) On2D(d); g_vb = nullptr; g_ib = nullptr; }
    return O_DIPUP(d, t, mi, nv, pc, idx, f, v, st);
}
static HRESULT __stdcall H_EndScene(IDirect3DDevice9* d) {
    if (!g_inReplay && g_active && !g_frameDone && !g_calls.empty() && g_rt0 == g_bb) ApplyShadows(d);
    return O_EndScene(d);
}
static HRESULT __stdcall H_Present(IDirect3DDevice9* d, const RECT* a, const RECT* b, HWND w, const RGNDATA* r) {
    static bool prev = false;
    if (g_cfg.toggleKey) {
        bool k = (GetAsyncKeyState(g_cfg.toggleKey) & 0x8000) != 0;
        if (k && !prev) { g_enabled = !g_enabled; Log("Toggle -> %s", g_enabled ? "ON" : "OFF"); }
        prev = k;
    }
    if (g_frame > 0 && g_frame % 600 == 0 && g_frame <= 6000) {
        Log("frame %d | gio game=%d:%02d | draw3D=%u rejVS=%u rejRT=%u rejZ=%u rejBlend=%u rejType=%u rejNoVB=%u rejProj=%u rejDist=%u rejDecl=%u OK=%u",
            g_frame, (int)*(volatile BYTE*)0xB70153, (int)*(volatile BYTE*)0xB70152,
            g_stat[0], g_stat[1], g_stat[2], g_stat[3], g_stat[4], g_stat[5], g_stat[6], g_stat[7], g_stat[8], g_stat[9], g_stat[10]);
        Log("          apply: ok=%u noCalls=%u banDem=%u loiTaiNguyen=%u tat/noMain=%u enabled=%d failed=%d",
            g_stat[11], g_stat[12], g_stat[13], g_stat[14], g_stat[15], (int)g_enabled, (int)g_failed);
        memset(g_stat, 0, sizeof(g_stat));
    }
    ClearCalls();
    g_frameDone = false; g_haveMain = false; g_frame++;
    return O_Present(d, a, b, w, r);
}
static HRESULT __stdcall H_Reset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* pp) {
    ClearCalls();
    ReleaseTargets();
    HRESULT hr = O_Reset(d, pp);
    if (SUCCEEDED(hr)) { ReacquireBackBuffer(d); g_failed = false; }
    return hr;
}

// ----------------------------------------------------------------------------
//  Install
// ----------------------------------------------------------------------------
static void InstallHooks(IDirect3DDevice9* dev) {
    g_dev = dev;
    for (int i = 0; i < 256; i++) g_rs[i] = 0;
    g_rs[D3DRS_ZENABLE] = 1; g_rs[D3DRS_ZWRITEENABLE] = 1; g_rs[D3DRS_CULLMODE] = D3DCULL_CCW;
    const D3DRENDERSTATETYPE track[] = { D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHATESTENABLE, D3DRS_ALPHABLENDENABLE,
                                         D3DRS_ALPHAREF, D3DRS_CULLMODE };
    for (auto s : track) { DWORD v; if (SUCCEEDED(dev->GetRenderState(s, &v))) g_rs[s] = v; }
    ReacquireBackBuffer(dev);

    void** vt = *(void***)dev;
    DWORD old;
    VirtualProtect(vt, 120 * sizeof(void*), PAGE_READWRITE, &old);
    // chi so vtable IDirect3DDevice9
    O_Reset = (Reset_t)vt[16];                 vt[16]  = (void*)H_Reset;
    O_Present = (Present_t)vt[17];             vt[17]  = (void*)H_Present;
    O_SetRT = (SetRT_t)vt[37];                 vt[37]  = (void*)H_SetRT;
    O_EndScene = (EndScene_t)vt[42];           vt[42]  = (void*)H_EndScene;
    O_SetTransform = (SetTransform_t)vt[44];   vt[44]  = (void*)H_SetTransform;
    O_SetRS = (SetRS_t)vt[57];                 vt[57]  = (void*)H_SetRS;
    O_SetTexture = (SetTexture_t)vt[65];       vt[65]  = (void*)H_SetTexture;
    O_DP = (DP_t)vt[81];                       vt[81]  = (void*)H_DP;
    O_DIP = (DIP_t)vt[82];                     vt[82]  = (void*)H_DIP;
    O_DPUP = (DPUP_t)vt[83];                   vt[83]  = (void*)H_DPUP;
    O_DIPUP = (DIPUP_t)vt[84];                 vt[84]  = (void*)H_DIPUP;
    O_SetDecl = (SetDecl_t)vt[87];             vt[87]  = (void*)H_SetDecl;
    O_SetFVF = (SetFVF_t)vt[89];               vt[89]  = (void*)H_SetFVF;
    O_SetVS = (SetVS_t)vt[92];                 vt[92]  = (void*)H_SetVS;
    O_SetStream = (SetStream_t)vt[100];        vt[100] = (void*)H_SetStream;
    O_SetIndices = (SetIndices_t)vt[104];      vt[104] = (void*)H_SetIndices;
    VirtualProtect(vt, 120 * sizeof(void*), old, &old);
    g_active = true;
    Log("Hooks installed. device=%p", (void*)dev);
}

static HMODULE g_self;

static DWORD WINAPI InitThread(LPVOID) {
    LoadConfig(g_self);
    Log("ShadowMapping.asi khoi dong");
    if (*(DWORD*)0x82457C != 0x94BF) {
        Log("Sai phien ban exe. Mod nay chi chay voi GTA SA 1.0 US (HOODLUM/compact).");
        return 0;
    }
    if (!g_cfg.enabled) { Log("Enabled=0 -> thoat"); return 0; }
    IDirect3DDevice9* dev = nullptr;
    for (int i = 0; i < 600 && !dev; i++) {          // doi toi 2 phut
        dev = *(IDirect3DDevice9**)0xC97C28;         // RenderWare D3D9 device (1.0 US)
        if (!dev) Sleep(200);
    }
    if (!dev) { Log("Khong tim thay D3D9 device"); return 0; }
    Sleep(1500);
    dev = *(IDirect3DDevice9**)0xC97C28;
    InstallHooks(dev);
    return 0;
}

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
    }
    return TRUE;
}
