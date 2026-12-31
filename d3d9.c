/*
 * Camera bridge between Boiling Point and RTX Remix.
 *
 * The game draws everything with vertex shaders and never calls SetTransform, which is where
 * Remix looks for the camera. This d3d9.dll loads the Remix one (d3d9_remix.dll, or the one from
 * Windows if that is missing) and, before each draw, passes on the matrices that the game
 * uploads as shader constants:
 *   c0-c3 projection, c12-c14 world-view (both transposed), c7.zw 2 / screen size for 2D.
 * The camera is the first view matrix of each frame, read from DX8RENDER.dll (found by the code
 * that uses it). Later ones often contain an object's position as well, so world matrices are
 * calculated as world-view x inverse camera. Sky draws get a viewport at depth 1.
 *
 * rtx.conf goes in the game folder, bridge.conf in .trex. Without disableTimeouts = False the
 * bridge gives up while Remix is still starting.
 *
 * Before the first 2D draw (HUD, menus) of a frame, an invisible triangle tells Remix that the UI
 * starts there. The game's sun (t_sun in game.dll) is passed on as a light.
 *
 * Create an empty file "bridge.dump" in the game folder to log one frame to bridge.log. While there
 * is a file "bridge.fps", the frame rate is logged every second instead of every ten.
 */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdarg.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define NCONST 96
typedef float M4[4][4];

static HMODULE g_real;
static FILE *g_log;
static float g_c[NCONST][4];
static const float *g_view, *g_world;           /* 4 rows of 3, inside DX8RENDER.dll */
static IDirect3DVertexShader9 *g_vs;
static int g_kind;                              /* of g_vs: 0 unknown, 1 = 3D, 2 = 2D */
static M4 g_sent[3]; static int g_sentOk;       /* what Remix has now: world, view, projection */
static int g_dump, g_draws, g_n3, g_n2, g_nBad, g_first2, g_last3;
static unsigned g_frame;
static int g_ui2d = 1;

static void Log(const char *f, ...)
{
    if (!g_log) return;
    va_list a; va_start(a, f); vfprintf(g_log, f, a); va_end(a);
    fputc('\n', g_log); fflush(g_log);
}

/* ---- which shaders are 2D ---- */
static struct { void *vs; int kind; } g_map[4096];
static int *Slot(void *vs)
{
    unsigned h = ((unsigned)(UINT_PTR)vs >> 3) * 2654435761u >> 20;
    for (int i = 0; i < 4096; i++, h = (h + 1) & 4095)
        if (g_map[h].vs == vs || !g_map[h].vs) { g_map[h].vs = vs; return &g_map[h].kind; }
    return &g_map[0].kind;
}

/* A shader that never reads the projection (c0-c3) places its vertices on the screen itself.
 * The compiler may keep its own numbers there (def), those do not count. */
static int Classify(const DWORD *t)
{
    unsigned def = 0, used = 0;
    for (t++; *t != 0x0000FFFF;) {
        DWORD op = *t & 0xFFFF;
        if (op == 0xFFFE) { t += 1 + ((*t >> 16) & 0x7FFF); continue; }
        t++;
        for (int first = 1; *t & 0x80000000; t++, first = 0) {
            DWORD type = ((*t >> 28) & 7) | ((*t >> 8) & 0x18), n = *t & 0x7FF;
            if (op == 0x51 && first) { if (n < 32) def |= 1u << n; t += 5; break; }     /* def */
            if (op == 0x1F) continue;                       /* dcl */
            if (!first && type == 2 && n < 4 && !(*t & 0x2000)) used |= 1u << n;
        }
    }
    return (used & ~def) ? 1 : 2;
}

/* ---- matrices ---- */
static void Identity(M4 m) { memset(m, 0, sizeof(M4)); m[0][0] = m[1][1] = m[2][2] = m[3][3] = 1; }
static void From43(M4 m, const float *f)
{
    for (int r = 0; r < 4; r++) { for (int c = 0; c < 3; c++) m[r][c] = f[r * 3 + c]; m[r][3] = r == 3; }
}
static void Mul(M4 o, M4 a, M4 b)
{
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++)
        o[r][c] = a[r][0] * b[0][c] + a[r][1] * b[1][c] + a[r][2] * b[2][c] + a[r][3] * b[3][c];
}
/* Inverse of a matrix whose last column is 0 0 0 1. */
static int Invert43(M4 o, M4 a)
{
    double c[3][3], det;
    for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) {
        int r1 = (k + 1) % 3, r2 = (k + 2) % 3, k1 = (r + 1) % 3, k2 = (r + 2) % 3;
        c[r][k] = (double)a[r1][k1] * a[r2][k2] - (double)a[r1][k2] * a[r2][k1];
    }
    det = a[0][0] * c[0][0] + a[0][1] * c[1][0] + a[0][2] * c[2][0];
    if (!(fabs(det) > 1e-12)) return 0;
    for (int r = 0; r < 3; r++) { for (int k = 0; k < 3; k++) o[r][k] = (float)(c[r][k] / det); o[r][3] = 0; }
    for (int k = 0; k < 3; k++) o[3][k] = (float)-((a[3][0] * c[0][k] + a[3][1] * c[1][k] + a[3][2] * c[2][k]) / det);
    o[3][3] = 1;
    return 1;
}
static void Send(IDirect3DDevice9 *d, int i, M4 m)
{
    static const D3DTRANSFORMSTATETYPE id[3] = { D3DTS_WORLD, D3DTS_VIEW, D3DTS_PROJECTION };
    if ((g_sentOk & (1 << i)) && !memcmp(g_sent[i], m, sizeof(M4))) return;
    memcpy(g_sent[i], m, sizeof(M4)); g_sentOk |= 1 << i;
    IDirect3DDevice9_SetTransform(d, id[i], (D3DMATRIX *)m);
}

static void FindMatrices(void)
{
    static const BYTE a[] = { 0x83, 0x26, 0xBF, 0x88, 0x46, 0x04, 0xB9 }, b[] = { 0x8D, 0x44, 0x24, 0x04, 0xBA };
    BYTE *m = (BYTE *)GetModuleHandleA("DX8RENDER.dll");
    if (!m) { Log("DX8RENDER.dll is not loaded"); return; }
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(m + ((IMAGE_DOS_HEADER *)m)->e_lfanew);
    BYTE *p = m + nt->OptionalHeader.BaseOfCode, *e = p + nt->OptionalHeader.SizeOfCode - 32;
    int n = 0;
    for (; p < e; p++) if (!memcmp(p, a, sizeof a) && !memcmp(p + 11, b, sizeof b)) {
        g_view = *(const float **)(p + 7); g_world = *(const float **)(p + 16); n++;
    }
    if (n != 1) g_view = g_world = NULL;
    Log("view matrix: %d match(es), view %p, world %p", n, (void *)g_view, (void *)g_world);
}

/* ---- the wrapper ----
 * The device the game gets is ours: every method jumps on to the real one, except those we
 * replace. The game asks for a "pure" device, which cannot be asked for its state, so the state
 * we need is remembered here. */
typedef struct { void **vt; void *real; } Wrap;
#define REAL(p) ((void *)((Wrap *)(void *)(p))->real)

static void *g_thunk;
static void *Thunk(int i)
{
    /* mov eax,[esp+4]; mov eax,[eax+4]; mov [esp+4],eax; mov ecx,[eax]; jmp [ecx+i*4] */
    static const BYTE code[] = { 0x8B, 0x44, 0x24, 0x04, 0x8B, 0x40, 0x04, 0x89, 0x44, 0x24, 0x04, 0x8B, 0x08, 0xFF, 0xA1 };
    if (!g_thunk) {
        g_thunk = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        for (int k = 0; k < 128; k++) { BYTE *p = (BYTE *)g_thunk + k * 32; memcpy(p, code, sizeof code); *(int *)(void *)(p + sizeof code) = k * 4; }
    }
    return (BYTE *)g_thunk + i * 32;
}
static Wrap *NewWrap(void *real, int methods)
{
    Wrap *w = calloc(1, sizeof *w); w->vt = calloc(methods, sizeof(void *)); w->real = real;
    for (int i = 0; i < methods; i++) w->vt[i] = Thunk(i);
    return w;
}
#define PUT(w, type, name, fn) ((type *)(void *)(w)->vt)->name = fn

static DWORD g_rs[256];
static void *g_tex[8], *g_ps, *g_decl; static UINT g_stride; static DWORD g_fvf;
static UINT g_rtw, g_rth;
static IDirect3DVertexBuffer9 *g_vb; static UINT g_vbOff;
static D3DVIEWPORT9 g_vp;
static M4 g_cam, g_camInv; static int g_camOk;      /* the camera of this frame */
static void Defaults(void)
{
    memset(g_rs, 0, sizeof g_rs); memset(g_tex, 0, sizeof g_tex);
    g_rs[D3DRS_ZENABLE] = 1; g_rs[D3DRS_ZWRITEENABLE] = 1; g_rs[D3DRS_LIGHTING] = 1; g_rs[D3DRS_COLORWRITEENABLE] = 15; g_rs[D3DRS_ALPHAFUNC] = D3DCMP_ALWAYS;
    g_ps = g_decl = NULL; g_vb = NULL; g_vbOff = g_stride = 0; g_vs = NULL; g_kind = 0; g_sentOk = 0; g_fvf = 0;
}

/* ---- draws ---- */
static void DumpDraw(const char *what, UINT prims, int type)
{
    static void *seen[64]; static int nseen;
    Log("%4d %s kind=%d type=%d prims=%u vs=%p ps=%p decl=%p fvf=%lx stride=%u rt=%ux%u z=%lu/%lu blend=%lu(%lu,%lu) test=%lu cw=%lx tex=%p %p %p %p",
        g_draws, what, g_kind, type, prims, (void *)g_vs, g_ps, g_decl, g_fvf, g_stride, g_rtw, g_rth, g_rs[D3DRS_ZENABLE], g_rs[D3DRS_ZWRITEENABLE],
        g_rs[D3DRS_ALPHABLENDENABLE], g_rs[D3DRS_SRCBLEND], g_rs[D3DRS_DESTBLEND], g_rs[D3DRS_ALPHATESTENABLE], g_rs[D3DRS_COLORWRITEENABLE],
        g_tex[0], g_tex[1], g_tex[2], g_tex[3]);
    if (g_kind == 1) {
        Log("     P %.4f %.4f %.5f %.4f | off %.4f %.4f | w %.3f", g_c[0][0], g_c[1][1], g_c[2][2], g_c[2][3], g_c[0][2], g_c[1][2], g_c[3][2]);
        if (g_view) Log("     V pos %.1f %.1f %.1f  W pos %.1f %.1f %.1f  WV pos %.1f %.1f %.1f", g_view[9], g_view[10], g_view[11],
            g_world[9], g_world[10], g_world[11], g_c[12][3], g_c[13][3], g_c[14][3]);
    }
    if (g_decl) {
        int i = 0; while (i < nseen && seen[i] != g_decl) i++;
        if (i == nseen && nseen < 64) {
            D3DVERTEXELEMENT9 el[65]; UINT n = 65; seen[nseen++] = g_decl;
            if (SUCCEEDED(IDirect3DVertexDeclaration9_GetDeclaration((IDirect3DVertexDeclaration9 *)g_decl, el, &n)))
                for (UINT k = 0; k < n && el[k].Stream != 0xFF; k++) Log("     decl %p s%d +%d type %d usage %d.%d", g_decl, el[k].Stream, el[k].Offset, el[k].Type, el[k].Usage, el[k].UsageIndex);
        }
    }
}

/* ---- the sun ----
 * The lights the game gives to its objects are blends, different for each. The sun itself is an
 * object in game.dll, t_sun, that puts itself at a fixed offset from the viewer every frame. Its
 * method for that is replaced in its table of virtual methods, both are exported by name. */
static D3DLIGHT9 g_sun; static int g_sunOk; static float g_sunPos[3]; static int g_sunSeen;
typedef void (__attribute__((thiscall)) *SunMsg)(BYTE *, int, void *, void *);
static SunMsg o_SunMsg;
static void __attribute__((thiscall)) H_SunMsg(BYTE *self, int m, void *a, void *b)
{
    o_SunMsg(self, m, a, b);
    if (m == 2) { memcpy(g_sunPos, self + 0x20, 12); g_sunSeen = 1; }
}
static void HookSun(void)
{
    static int done; HMODULE m;
    if (done || !(m = GetModuleHandleA("game.dll"))) return;
    done = 1;
    void *f = (void *)GetProcAddress(m, "?clRcvMsg@t_sun@@UAEXHPAX0@Z"), **t = (void **)GetProcAddress(m, "??_7t_sun@@6B@");
    for (int i = 0; f && t && i < 64; i++) if (t[i] == f) {
        DWORD old; VirtualProtect(&t[i], 4, PAGE_EXECUTE_READWRITE, &old);
        o_SunMsg = (SunMsg)f; t[i] = (void *)H_SunMsg; VirtualProtect(&t[i], 4, old, &old);
        Log("sun found, method %d", i); return;
    }
    Log("no sun in game.dll");
}
static void PassSun(IDirect3DDevice9 *d)        /* once per frame, when the camera is known */
{
    if (g_sunSeen && g_camOk) {
        float w[3], l = 0;
        for (int k = 0; k < 3; k++) { w[k] = g_sunPos[k] - g_camInv[3][k]; l += w[k] * w[k]; }
        l = sqrtf(l);
        if (g_dump) Log("     sun towards %.3f %.3f %.3f, distance %.0f, camera at %.0f %.0f %.0f looks %.3f %.3f %.3f", w[0] / l, w[1] / l, w[2] / l, l,
            g_camInv[3][0], g_camInv[3][1], g_camInv[3][2], g_camInv[2][0], g_camInv[2][1], g_camInv[2][2]);
        if (l > 1000) {
            for (int k = 0; k < 3; k++) w[k] /= -l;
            /* small steps are skipped, every change is a new light to Remix */
            if (!g_sunOk || w[0] * g_sun.Direction.x + w[1] * g_sun.Direction.y + w[2] * g_sun.Direction.z < 0.99999f) {
                if (!g_sunOk) Log("sun towards %.3f %.3f %.3f", -w[0], -w[1], -w[2]);
                g_sun.Type = D3DLIGHT_DIRECTIONAL; g_sun.Diffuse = (D3DCOLORVALUE){ 1, 0.93f, 0.8f, 1 };
                g_sun.Direction = (D3DVECTOR){ w[0], w[1], w[2] }; g_sunOk = 1;
            }
        }
    }
    int on = g_sunOk && g_sunSeen && g_sun.Direction.y < -0.02f;    /* not at night, not in the menu */
    static int was; if (on) IDirect3DDevice9_SetLight(d, 0, &g_sun);
    if (on || was) IDirect3DDevice9_LightEnable(d, 0, on);
    was = on; g_sunSeen = 0;
}

/* Tells Remix that the scene is complete and the UI starts: one triangle as fixed function with a
 * flat projection, and an alpha test that no pixel passes. It is a draw of our own because Remix
 * drops some of the game's before it looks for UI, such as lines. */
static void StartUI(IDirect3DDevice9 *d)
{
    static const struct { float x, y, z; DWORD c; float u, v; } t[3] = { { -1, -1, 0, 0, 0, 0 }, { -1, 1, 0, 0, 0, 1 }, { 1, -1, 0, 0, 1, 0 } };
    static const struct { D3DRENDERSTATETYPE s; DWORD v; } rs[] = {
        { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_LIGHTING, FALSE }, { D3DRS_FOGENABLE, FALSE }, { D3DRS_ALPHATESTENABLE, TRUE },
        { D3DRS_ALPHAFUNC, D3DCMP_NEVER }, { D3DRS_COLORWRITEENABLE, 15 }, { D3DRS_STENCILENABLE, FALSE } };
    M4 i; Identity(i);
    for (unsigned k = 0; k < sizeof rs / sizeof *rs; k++) IDirect3DDevice9_SetRenderState(d, rs[k].s, rs[k].v);
    IDirect3DDevice9_SetVertexShader(d, NULL); IDirect3DDevice9_SetPixelShader(d, NULL);
    IDirect3DDevice9_SetFVF(d, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    Send(d, 0, i); Send(d, 1, i); Send(d, 2, i);
    IDirect3DDevice9_DrawPrimitiveUP(d, D3DPT_TRIANGLELIST, 1, t, sizeof *t);
    /* everything back to what the game set, the draw above also takes stream 0 away */
    for (unsigned k = 0; k < sizeof rs / sizeof *rs; k++) IDirect3DDevice9_SetRenderState(d, rs[k].s, g_rs[rs[k].s]);
    IDirect3DDevice9_SetVertexShader(d, g_vs); IDirect3DDevice9_SetPixelShader(d, g_ps);
    if (g_decl) IDirect3DDevice9_SetVertexDeclaration(d, g_decl); else IDirect3DDevice9_SetFVF(d, g_fvf);
    IDirect3DDevice9_SetStreamSource(d, 0, g_vb, g_vbOff, g_stride);
}

static int Before(IDirect3DDevice9 *d, const char *what, UINT prims, int type)
{
    if (g_dump) DumpDraw(what, prims, type);
    g_draws++;
    if (!g_vs) return 0;
    if (g_kind == 1) {
        M4 p, w, wv, t;
        g_n3++; g_last3 = g_draws;
        for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) p[r][c] = g_c[c][r];
        for (int r = 0; r < 4; r++) { for (int c = 0; c < 3; c++) wv[r][c] = g_c[12 + c][r]; wv[r][3] = r == 3; }
        /* The game often puts an object's own position in the view matrix, so only the first view
         * of a frame is the camera. Every world matrix follows from what the shader really uses. */
        if (!g_camOk) {
            if (g_view) From43(g_cam, g_view); else memcpy(g_cam, wv, sizeof g_cam);
            g_camOk = Invert43(g_camInv, g_cam);
            if (g_dump) Log("     camera taken here, usable %d", g_camOk);
            PassSun(d);
        }
        if (g_camOk && Invert43(t, wv)) Mul(w, wv, g_camInv);
        else { Identity(w); g_nBad++; if (g_dump) Log("     no usable world matrix"); }
        Send(d, 0, w); Send(d, 1, g_cam); Send(d, 2, p);
        /* The sky has a projection of its own that starts far away. Remix takes a viewport at
         * depth 1 as sky. */
        if (g_vp.Width && p[2][2] > 0 && -p[3][2] / p[2][2] > 10000) {
            D3DVIEWPORT9 s = g_vp; s.MinZ = s.MaxZ = 1;
            if (g_dump) Log("     sky");
            IDirect3DDevice9_SetViewport(d, &s);
            return 1;
        }
        return 0;
    }
    g_n2++;
    if (g_first2) return 0;
    g_first2 = g_draws;
    if (!g_ui2d) return 0;
    static int lines; if (type < D3DPT_TRIANGLELIST && !lines++) Log("frame starts its 2D part with lines");
    StartUI(d);
    return 0;
}
static void After(IDirect3DDevice9 *d, int sky)
{
    if (!sky) return;
    IDirect3DDevice9_SetViewport(d, &g_vp);
}

/* ---- replaced methods ---- */
#define DEV IDirect3DDevice9 *d = REAL(t)
typedef IDirect3DDevice9 Dev;
static HRESULT WINAPI H_DP(Dev *t, D3DPRIMITIVETYPE y, UINT s, UINT n)
{ DEV; int k = Before(d, "DP ", n, y); HRESULT r = IDirect3DDevice9_DrawPrimitive(d, y, s, n); After(d, k); return r; }
static HRESULT WINAPI H_DIP(Dev *t, D3DPRIMITIVETYPE y, INT b, UINT m, UINT v, UINT s, UINT n)
{ DEV; int k = Before(d, "DIP", n, y); HRESULT r = IDirect3DDevice9_DrawIndexedPrimitive(d, y, b, m, v, s, n); After(d, k); return r; }
static HRESULT WINAPI H_SetVS(Dev *t, IDirect3DVertexShader9 *vs)
{ DEV; g_vs = vs; g_kind = vs ? *Slot(vs) : 0; return IDirect3DDevice9_SetVertexShader(d, vs); }
static HRESULT WINAPI H_CreateVS(Dev *t, const DWORD *c, IDirect3DVertexShader9 **o)
{
    DEV; HRESULT r = IDirect3DDevice9_CreateVertexShader(d, c, o);
    if (SUCCEEDED(r) && o && *o && c) { int k = Classify(c); *Slot(*o) = k; Log("vertex shader %p version %lx: %s", (void *)*o, *c & 0xFFFF, k == 2 ? "2D" : "3D"); }
    return r;
}
static HRESULT WINAPI H_SetC(Dev *t, UINT s, const float *f, UINT n)
{ DEV; if (f && s < NCONST) memcpy(g_c[s], f, 16 * (n < NCONST - s ? n : NCONST - s)); return IDirect3DDevice9_SetVertexShaderConstantF(d, s, f, n); }
static HRESULT WINAPI H_SetRS(Dev *t, D3DRENDERSTATETYPE s, DWORD v)
{ DEV; if ((unsigned)s < 256) g_rs[s] = v; return IDirect3DDevice9_SetRenderState(d, s, v); }
static HRESULT WINAPI H_SetTex(Dev *t, DWORD s, IDirect3DBaseTexture9 *x)
{ DEV; if (s < 8) g_tex[s] = x; return IDirect3DDevice9_SetTexture(d, s, x); }
static HRESULT WINAPI H_SetPS(Dev *t, IDirect3DPixelShader9 *p) { DEV; g_ps = p; return IDirect3DDevice9_SetPixelShader(d, p); }
static HRESULT WINAPI H_SetDecl(Dev *t, IDirect3DVertexDeclaration9 *p) { DEV; g_decl = p; g_fvf = 0; return IDirect3DDevice9_SetVertexDeclaration(d, p); }
static HRESULT WINAPI H_SetFVF(Dev *t, DWORD f) { DEV; g_fvf = f; g_decl = NULL; return IDirect3DDevice9_SetFVF(d, f); }
static HRESULT WINAPI H_SetStream(Dev *t, UINT n, IDirect3DVertexBuffer9 *b, UINT o, UINT s)
{ DEV; if (!n) { g_stride = s; g_vb = b; g_vbOff = o; } return IDirect3DDevice9_SetStreamSource(d, n, b, o, s); }
static HRESULT WINAPI H_SetRT(Dev *t, DWORD i, IDirect3DSurface9 *s)
{
    DEV; if (!i && s) { D3DSURFACE_DESC e; if (SUCCEEDED(IDirect3DSurface9_GetDesc(s, &e))) { g_rtw = e.Width; g_rth = e.Height; g_vp = (D3DVIEWPORT9){ 0, 0, e.Width, e.Height, 0, 1 }; } if (g_dump) Log("---- render target %ux%u format %d", g_rtw, g_rth, e.Format); }
    return IDirect3DDevice9_SetRenderTarget(d, i, s);
}
static HRESULT WINAPI H_SetVP(Dev *t, const D3DVIEWPORT9 *v) { DEV; if (v) g_vp = *v; return IDirect3DDevice9_SetViewport(d, v); }
static HRESULT WINAPI H_Clear(Dev *t, DWORD n, const D3DRECT *r, DWORD f, D3DCOLOR c, float z, DWORD s)
{ DEV; if (g_dump) Log("---- clear flags %lx", f); return IDirect3DDevice9_Clear(d, n, r, f, c, z, s); }

static void EndFrame(void)
{
    static DWORD tick; DWORD now = GetTickCount();
    HookSun();
    if (g_dump) { Log("==== frame %u: %d draws, %d 3D (%d without world), %d 2D, first 2D %d, last 3D %d", g_frame, g_draws, g_n3, g_nBad, g_n2, g_first2, g_last3); g_dump = 0; }
    if (now - tick > 1000) {
        static unsigned last; static DWORD lt; static int sec;
        if (lt && (++sec % 10 == 0 || GetFileAttributesA("bridge.fps") != INVALID_FILE_ATTRIBUTES)) Log("frame %u, %.0f fps, %d 3D, %d 2D", g_frame, (g_frame - last) * 1000.0 / (now - lt), g_n3, g_n2);
        last = g_frame; lt = now; tick = now;
        if (GetFileAttributesA("bridge.dump") != INVALID_FILE_ATTRIBUTES) { DeleteFileA("bridge.dump"); g_dump = 1; Log("==== dump"); }
    }
    g_frame++; g_draws = g_n3 = g_n2 = g_nBad = g_first2 = g_last3 = g_camOk = 0;
}
static HRESULT WINAPI H_Present(Dev *t, const RECT *a, const RECT *b, HWND w, const RGNDATA *g)
{ DEV; EndFrame(); return IDirect3DDevice9_Present(d, a, b, w, g); }
static HRESULT WINAPI H_Reset(Dev *t, D3DPRESENT_PARAMETERS *p) { DEV; Defaults(); Log("reset"); return IDirect3DDevice9_Reset(d, p); }

/* The game can also present through a swap chain. */
static HRESULT WINAPI H_ScPresent(IDirect3DSwapChain9 *t, const RECT *a, const RECT *b, HWND w, const RGNDATA *g, DWORD f)
{ EndFrame(); return IDirect3DSwapChain9_Present((IDirect3DSwapChain9 *)REAL(t), a, b, w, g, f); }
static void WrapChain(HRESULT r, IDirect3DSwapChain9 **o)
{
    if (FAILED(r) || !o || !*o) return;
    Wrap *w = NewWrap(*o, 10); PUT(w, IDirect3DSwapChain9Vtbl, Present, H_ScPresent); *o = (void *)w;
}
static HRESULT WINAPI H_GetSC(Dev *t, UINT i, IDirect3DSwapChain9 **o) { DEV; HRESULT r = IDirect3DDevice9_GetSwapChain(d, i, o); WrapChain(r, o); return r; }
static HRESULT WINAPI H_AddSC(Dev *t, D3DPRESENT_PARAMETERS *p, IDirect3DSwapChain9 **o)
{
    DEV; HRESULT r = IDirect3DDevice9_CreateAdditionalSwapChain(d, p, o); WrapChain(r, o);
    Log("extra swap chain %lx, %ux%u", r, p ? p->BackBufferWidth : 0, p ? p->BackBufferHeight : 0); return r;
}

static HRESULT (WINAPI *o_CreateDevice)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **);
static HRESULT WINAPI H_CreateDevice(IDirect3D9 *t, UINT a, D3DDEVTYPE y, HWND w, DWORD f, D3DPRESENT_PARAMETERS *p, IDirect3DDevice9 **o)
{
    HRESULT r = o_CreateDevice(t, a, y, w, f, p, o);
    Log("CreateDevice %lx, flags %lx, %ux%u", r, f, p ? p->BackBufferWidth : 0, p ? p->BackBufferHeight : 0);
    if (FAILED(r) || !o || !*o) return r;
    Defaults(); FindMatrices();
    if (p) { g_rtw = p->BackBufferWidth; g_rth = p->BackBufferHeight; }
    Wrap *x = NewWrap(*o, 119);
#define P(n, fn) PUT(x, IDirect3DDevice9Vtbl, n, fn)
    P(DrawPrimitive, H_DP); P(DrawIndexedPrimitive, H_DIP); P(SetVertexShader, H_SetVS); P(CreateVertexShader, H_CreateVS);
    P(SetVertexShaderConstantF, H_SetC); P(SetRenderState, H_SetRS); P(SetTexture, H_SetTex); P(SetPixelShader, H_SetPS);
    P(SetVertexDeclaration, H_SetDecl); P(SetFVF, H_SetFVF); P(SetStreamSource, H_SetStream); P(SetViewport, H_SetVP); P(SetRenderTarget, H_SetRT);
    P(Clear, H_Clear); P(Present, H_Present); P(Reset, H_Reset); P(GetSwapChain, H_GetSC); P(CreateAdditionalSwapChain, H_AddSC);
#undef P
    *o = (void *)x;
    return r;
}
IDirect3D9 *WINAPI B_Direct3DCreate9(UINT sdk)
{
    static IDirect3D9 *(WINAPI *create)(UINT);
    if (!create) {
        char s[MAX_PATH];
        g_log = fopen("bridge.log", "w");
        g_ui2d = GetFileAttributesA("bridge.no2d") == INVALID_FILE_ATTRIBUTES;
        g_real = LoadLibraryA("d3d9_remix.dll");
        Log(g_real ? "using d3d9_remix.dll" : "no d3d9_remix.dll, using the one from Windows");
        if (!g_real) { GetSystemDirectoryA(s, sizeof s - 12); strcat(s, "\\d3d9.dll"); g_real = LoadLibraryA(s); }
        if (g_real) create = (void *)GetProcAddress(g_real, "Direct3DCreate9");
        if (!create) return NULL;
    }
    IDirect3D9 *r = create(sdk);
    if (r && !o_CreateDevice) {
        void **s = (void **)&r->lpVtbl->CreateDevice; DWORD old;
        o_CreateDevice = r->lpVtbl->CreateDevice;
        if (VirtualProtect(s, 4, PAGE_EXECUTE_READWRITE, &old)) { *s = H_CreateDevice; VirtualProtect(s, 4, old, &old); }
    }
    return r;
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID x) { (void)x; if (why == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(h); return TRUE; }
