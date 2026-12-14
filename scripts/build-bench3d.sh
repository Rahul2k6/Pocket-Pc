#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK_DIR="$ROOT_DIR/build/bench3d"
LLVM_MINGW="${LLVM_MINGW:-$HOME/toolchains/llvm-mingw}"

mkdir -p "$WORK_DIR"

cat > "$WORK_DIR/bench3d_x64.cpp" << 'EOF'
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef HRESULT(WINAPI *PFN_D3DCompile)(
    LPCVOID, SIZE_T, LPCSTR, const void *, void *, LPCSTR, LPCSTR, UINT, UINT,
    ID3DBlob **, ID3DBlob **);

struct BenchCB {
    float time_sec;
    float width;
    float height;
    float fps;
};

static const char *kHlsl = R"(
cbuffer CB : register(b0) {
    float time_sec;
    float width;
    float height;
    float fps;
};

struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

VSOut vs_main(uint vid : SV_VertexID) {
    VSOut o;
    float2 p = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? -3.0 : 1.0);
    o.pos = float4(p, 0.0, 1.0);
    o.uv  = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    return o;
}

float hash21(float2 p) {
    p = frac(p * float2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return frac(p.x * p.y);
}

float noise3(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float n00 = hash21(i.xy + i.z * 17.0);
    float n10 = hash21(i.xy + float2(1.0, 0.0) + i.z * 17.0);
    float n01 = hash21(i.xy + float2(0.0, 1.0) + i.z * 17.0);
    float n11 = hash21(i.xy + float2(1.0, 1.0) + i.z * 17.0);
    float n0 = lerp(lerp(n00, n10, f.x), lerp(n01, n11, f.x), f.y);
    float m00 = hash21(i.xy + (i.z + 1.0) * 17.0);
    float m10 = hash21(i.xy + float2(1.0, 0.0) + (i.z + 1.0) * 17.0);
    float m01 = hash21(i.xy + float2(0.0, 1.0) + (i.z + 1.0) * 17.0);
    float m11 = hash21(i.xy + float2(1.0, 1.0) + (i.z + 1.0) * 17.0);
    float n1 = lerp(lerp(m00, m10, f.x), lerp(m01, m11, f.x), f.y);
    return lerp(n0, n1, f.z);
}

float fbm(float3 p) {
    float v = 0.0;
    float a = 0.5;
    for (int i = 0; i < 4; i++) {
        v += a * noise3(p);
        p = p * 2.03 + float3(1.7, 9.2, 3.4);
        a *= 0.5;
    }
    return v;
}

float map_scene(float3 p) {
    /* Rotating torus monolith + bumpy ground + pillars (heavy fragment test) */
    float ca = cos(time_sec * 0.7), sa = sin(time_sec * 0.7);
    float3 q = p - float3(0.0, 0.35, 0.0);
    q.xz = float2(ca * q.x - sa * q.z, sa * q.x + ca * q.z);
    float cb = cos(time_sec * 0.45), sb = sin(time_sec * 0.45);
    q.xy = float2(cb * q.x - sb * q.y, sb * q.x + cb * q.y);

    float2 t = float2(length(q.xz) - 0.85, q.y);
    float torus = length(t) - 0.28;
    float core = length(q) - 0.42;
    float disp = 0.06 * sin(q.x * 9.0) * sin(q.y * 9.0) * sin(q.z * 9.0);
    float hero = min(torus, core + disp);

    float floor_d = p.y + 0.95 - 0.14 * sin(p.x * 1.4) * cos(p.z * 1.4);
    float3 r = p;
    r.xz = fmod(abs(r.xz) + 2.5, 5.0) - 2.5;
    float pillars = max(length(r.xz) - 0.38, abs(p.y) - 2.6);
    if (length(p.xz) < 2.2) pillars = 10.0;

    return min(hero, min(floor_d, pillars));
}

float3 calc_normal(float3 p) {
    float e = 0.004;
    return normalize(float3(
        map_scene(p + float3(e, 0, 0)) - map_scene(p - float3(e, 0, 0)),
        map_scene(p + float3(0, e, 0)) - map_scene(p - float3(0, e, 0)),
        map_scene(p + float3(0, 0, e)) - map_scene(p - float3(0, 0, e))
    ));
}

float box2d(float2 p, float2 b) {
    float2 d = abs(p) - b;
    return max(d.x, d.y);
}

float digit_mask(int d, float2 uv) {
    /* uv in [0,1]x[0,1] inside digit cell */
    int m = 0;
    if (d == 0) m = 63;
    else if (d == 1) m = 6;
    else if (d == 2) m = 91;
    else if (d == 3) m = 79;
    else if (d == 4) m = 102;
    else if (d == 5) m = 109;
    else if (d == 6) m = 125;
    else if (d == 7) m = 7;
    else if (d == 8) m = 127;
    else if (d == 9) m = 111;
    float t = 0.14;
    float hit = 0.0;
    if ((m & 1)  != 0 && box2d(uv - float2(0.5, 0.12), float2(0.32, t * 0.6)) < 0.0) hit = 1.0;
    if ((m & 2)  != 0 && box2d(uv - float2(0.82, 0.30), float2(t * 0.6, 0.18)) < 0.0) hit = 1.0;
    if ((m & 4)  != 0 && box2d(uv - float2(0.82, 0.70), float2(t * 0.6, 0.18)) < 0.0) hit = 1.0;
    if ((m & 8)  != 0 && box2d(uv - float2(0.5, 0.88), float2(0.32, t * 0.6)) < 0.0) hit = 1.0;
    if ((m & 16) != 0 && box2d(uv - float2(0.18, 0.70), float2(t * 0.6, 0.18)) < 0.0) hit = 1.0;
    if ((m & 32) != 0 && box2d(uv - float2(0.18, 0.30), float2(t * 0.6, 0.18)) < 0.0) hit = 1.0;
    if ((m & 64) != 0 && box2d(uv - float2(0.5, 0.50), float2(0.32, t * 0.6)) < 0.0) hit = 1.0;
    return hit;
}

float draw_number(int val, int digits, float2 px, float2 origin, float2 cell_sz) {
    float hit = 0.0;
    int v = max(val, 0);
    for (int i = digits - 1; i >= 0; i--) {
        int q = v / 10;
        int d = v - q * 10;
        v = q;
        float2 pos = origin + float2((float)i * (cell_sz.x * 1.25), 0.0);
        float2 local = (px - pos) / cell_sz;
        if (local.x >= 0.0 && local.x <= 1.0 && local.y >= 0.0 && local.y <= 1.0)
            hit = max(hit, digit_mask(d, local));
    }
    return hit;
}

float4 ps_main(VSOut input) : SV_TARGET {
    float2 px = input.uv * float2(width, height);

    /* Top-left HUD panel: large green FPS + yellow Render Width / Height */
    if (px.x >= 12.0 && px.x <= 210.0 && px.y >= 12.0 && px.y <= 92.0) {
        float2 cell1 = float2(18.0, 30.0);
        float2 cell2 = float2(11.0, 18.0);
        float hud = draw_number((int)(fps + 0.5), 3, px, float2(20.0, 18.0), cell1);
        float res_hit = 0.0;
        res_hit = max(res_hit, draw_number((int)width,  4, px, float2(20.0, 58.0), cell2));
        res_hit = max(res_hit, draw_number((int)height, 4, px, float2(86.0, 58.0), cell2));
        float3 hud_col = float3(0.06, 0.08, 0.10);
        if (hud > 0.5) hud_col = float3(0.20, 1.00, 0.35);
        if (res_hit > 0.5) hud_col = float3(0.95, 0.85, 0.25);
        return float4(hud_col, 1.0);
    }

    float2 ndc = (px - 0.5 * float2(width, height)) / height;
    ndc.y = -ndc.y;

    float cam_a = time_sec * 0.25;
    float3 ro = float3(sin(cam_a) * 3.4, 0.85, cos(cam_a) * 3.4);
    float3 ta = float3(0.0, 0.15, 0.0);
    float3 fw = normalize(ta - ro);
    float3 rt = normalize(cross(float3(0.0, 1.0, 0.0), fw));
    float3 up = cross(fw, rt);
    float3 rd = normalize(fw * 1.5 + rt * ndc.x + up * ndc.y);

    float t = 0.0;
    float hit = 0.0;
    for (int i = 0; i < 48; i++) {
        float d = map_scene(ro + rd * t);
        if (d < 0.004) { hit = 1.0; break; }
        t += d;
        if (t > 18.0) break;
    }

    float3 col = float3(0.04, 0.05, 0.08);
    if (hit > 0.5) {
        float3 p = ro + rd * t;
        float3 n = calc_normal(p);
        float tex = fbm(p * 3.2);
        float3 light_pos = float3(sin(time_sec * 1.2) * 1.8, 1.4, cos(time_sec * 1.2) * 1.8);
        float3 ldir = normalize(light_pos - p);
        float ldist = length(light_pos - p);
        float atten = 2.6 / (1.0 + ldist * ldist * 0.45);
        float diff = max(dot(n, ldir), 0.0);
        float3 hdir = normalize(ldir - rd);
        float spec = pow(max(dot(n, hdir), 0.0), 24.0);

        /* Soft shadow march */
        float sh = 1.0;
        float st = 0.04;
        for (int s = 0; s < 14; s++) {
            float sd = map_scene(p + n * 0.01 + ldir * st);
            sh = min(sh, clamp(8.0 * sd / st, 0.0, 1.0));
            st += clamp(sd, 0.04, 0.4);
        }

        float3 albedo = lerp(float3(0.18, 0.16, 0.20), float3(0.55, 0.36, 0.22), tex);
        float3 fire = float3(1.0, 0.58, 0.22);
        float3 rim = float3(0.18, 0.28, 0.48) * pow(1.0 - max(dot(n, -rd), 0.0), 3.0);
        col = albedo * (0.12 + diff * sh * atten * fire * 1.6) + spec * sh * atten * fire + rim;
        col = lerp(col, float3(0.04, 0.05, 0.08), 1.0 - exp(-0.025 * t * t));
    }

    col = col / (1.0 + col);
    col = pow(max(col, float3(0.0001, 0.0001, 0.0001)), float3(0.4545, 0.4545, 0.4545));
    return float4(col, 1.0);
}
)";

static int g_width = 1280;
static int g_height = 720;

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) {
        PostQuitMessage(0);
        return 0;
    }
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE prev, LPSTR cmd, int show) {
    g_width  = GetSystemMetrics(SM_CXSCREEN);
    g_height = GetSystemMetrics(SM_CYSCREEN);
    if (g_width < 320 || g_height < 200) {
        g_width = 1280;
        g_height = 720;
    }

    WNDCLASSA wc{};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst;
    wc.lpszClassName = "PocketPcBench3D";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowA(
        "PocketPcBench3D", "Pocket-Pc 3D Benchmark",
        WS_POPUP | WS_VISIBLE,
        0, 0, g_width, g_height, NULL, NULL, hInst, NULL);
    if (!hwnd) return 1;

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = (UINT)g_width;
    sd.BufferDesc.Height = (UINT)g_height;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain *swapchain = nullptr;
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        nullptr, 0, D3D11_SDK_VERSION,
        &sd, &swapchain, &device, &fl, &ctx);
    if (FAILED(hr)) {
        MessageBoxA(hwnd, "D3D11CreateDeviceAndSwapChain failed", "Bench3D", MB_OK);
        return 2;
    }

    HMODULE d3dc = LoadLibraryA("d3dcompiler_47.dll");
    auto compile = d3dc ? (PFN_D3DCompile)GetProcAddress(d3dc, "D3DCompile") : nullptr;
    if (!compile) return 3;

    ID3DBlob *vsBlob = nullptr, *psBlob = nullptr, *errBlob = nullptr;
    if (FAILED(compile(kHlsl, strlen(kHlsl), nullptr, nullptr, nullptr, "vs_main", "vs_4_0", 0, 0, &vsBlob, &errBlob))) {
        MessageBoxA(hwnd, errBlob ? (const char *)errBlob->GetBufferPointer() : "VS fail", "Shader", MB_OK);
        return 4;
    }
    if (FAILED(compile(kHlsl, strlen(kHlsl), nullptr, nullptr, nullptr, "ps_main", "ps_4_0", 0, 0, &psBlob, &errBlob))) {
        MessageBoxA(hwnd, errBlob ? (const char *)errBlob->GetBufferPointer() : "PS fail", "Shader", MB_OK);
        return 5;
    }

    ID3D11VertexShader *vs = nullptr;
    ID3D11PixelShader *ps = nullptr;
    device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vs);
    device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &ps);

    ID3D11Texture2D *backbuf = nullptr;
    swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&backbuf);
    ID3D11RenderTargetView *rtv = nullptr;
    device->CreateRenderTargetView(backbuf, nullptr, &rtv);
    backbuf->Release();

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(BenchCB);
    cbd.Usage = D3D11_USAGE_DEFAULT;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer *cb = nullptr;
    device->CreateBuffer(&cbd, nullptr, &cb);

    LARGE_INTEGER freq, t0, last_report;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    last_report = t0;

    int frames_since = 0;
    float current_fps = 0.0f;

    MSG msg{};
    for (;;) {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto done;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }

        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        double elapsed = (double)(now.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
        double dt = (double)(now.QuadPart - last_report.QuadPart) / (double)freq.QuadPart;
        if (dt >= 0.5 && frames_since > 0) {
            current_fps = (float)(frames_since / dt);
            double ms = 1000.0 / (current_fps > 0.01f ? current_fps : 0.01f);
            printf("BENCH RES=%dx%d FPS=%.1f (%.1f ms)\n", g_width, g_height, current_fps, ms);
            fflush(stdout);
            frames_since = 0;
            last_report = now;
        }

        BenchCB data{(float)elapsed, (float)g_width, (float)g_height, current_fps};
        ctx->UpdateSubresource(cb, 0, nullptr, &data, 0, 0);

        D3D11_VIEWPORT vp{0.0f, 0.0f, (float)g_width, (float)g_height, 0.0f, 1.0f};
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->RSSetViewports(1, &vp);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &cb);
        ctx->Draw(3, 0);

        swapchain->Present(0, 0);
        frames_since++;
    }

done:
    cb->Release();
    rtv->Release();
    ps->Release();
    vs->Release();
    psBlob->Release();
    vsBlob->Release();
    ctx->Release();
    device->Release();
    swapchain->Release();
    return 0;
}
EOF

"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang++" -O2 -mwindows \
    "$WORK_DIR/bench3d_x64.cpp" \
    -ld3d11 -ldxgi -luser32 -lgdi32 -lm \
    -o "$WORK_DIR/bench3d_x64.exe"

ls -lh "$WORK_DIR/bench3d_x64.exe"
adb push "$WORK_DIR/bench3d_x64.exe" /sdcard/Download/bench3d_x64.exe
echo "Pushed to /sdcard/Download/bench3d_x64.exe! Open Pocket-Pc -> Choose Windows EXE -> Download/bench3d_x64.exe"
