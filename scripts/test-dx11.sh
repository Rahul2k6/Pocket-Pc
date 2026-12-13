#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEST_DIR="$ROOT_DIR/build/dx11-test"
LLVM_MINGW="${LLVM_MINGW:-$HOME/toolchains/llvm-mingw}"

mkdir -p "$TEST_DIR"

cat > "$TEST_DIR/dx11_x64.cpp" << 'EOF'
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <math.h>
#include <stdio.h>

typedef HRESULT(WINAPI *PFN_D3DCompile)(
    LPCVOID, SIZE_T, LPCSTR, const void *, void *, LPCSTR, LPCSTR, UINT, UINT,
    ID3DBlob **, ID3DBlob **);

struct Vertex {
    float x, y;
    float r, g, b, a;
};

static const char *kHlsl = R"(
cbuffer CB : register(b0) { float angle; float aspect; float2 pad; };
struct VSIn { float2 pos : POSITION; float4 col : COLOR; };
struct PSIn { float4 pos : SV_POSITION; float4 col : COLOR; };
PSIn vs_main(VSIn i) {
    PSIn o;
    float c = cos(angle), s = sin(angle);
    float2 p = float2(i.pos.x * c - i.pos.y * s, i.pos.x * s + i.pos.y * c);
    p.x /= aspect;
    o.pos = float4(p, 0.0, 1.0);
    o.col = i.col;
    return o;
}
float4 ps_main(PSIn i) : SV_TARGET { return i.col; }
)";

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE prev, LPSTR cmd, int show) {
    WNDCLASSA wc{};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst;
    wc.lpszClassName = "Dx11TestWnd";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowA(
        "Dx11TestWnd", "Pocket-Pc DX11 3D Triangle + DXVK (x86_64)",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        100, 140, 800, 480, NULL, NULL, hInst, NULL);
    if (!hwnd) return 1;

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 800;
    sd.BufferDesc.Height = 480;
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
        char msg[128];
        snprintf(msg, sizeof(msg), "D3D11CreateDeviceAndSwapChain failed: 0x%08lx", (unsigned long)hr);
        MessageBoxA(hwnd, msg, "DX11 Error", MB_OK | MB_ICONERROR);
        return 2;
    }

    HMODULE d3dc = LoadLibraryA("d3dcompiler_47.dll");
    auto compile = d3dc ? (PFN_D3DCompile)GetProcAddress(d3dc, "D3DCompile") : nullptr;
    if (!compile) {
        MessageBoxA(hwnd, "Missing D3DCompile in d3dcompiler_47.dll", "DX11 Error", MB_OK | MB_ICONERROR);
        return 3;
    }

    ID3DBlob *vsBlob = nullptr, *psBlob = nullptr, *errBlob = nullptr;
    if (FAILED(compile(kHlsl, strlen(kHlsl), nullptr, nullptr, nullptr, "vs_main", "vs_4_0", 0, 0, &vsBlob, &errBlob))) {
        MessageBoxA(hwnd, errBlob ? (const char *)errBlob->GetBufferPointer() : "VS compile failed", "Shader Error", MB_OK);
        return 4;
    }
    if (FAILED(compile(kHlsl, strlen(kHlsl), nullptr, nullptr, nullptr, "ps_main", "ps_4_0", 0, 0, &psBlob, &errBlob))) {
        MessageBoxA(hwnd, errBlob ? (const char *)errBlob->GetBufferPointer() : "PS compile failed", "Shader Error", MB_OK);
        return 5;
    }

    ID3D11VertexShader *vs = nullptr;
    ID3D11PixelShader *ps = nullptr;
    device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vs);
    device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &ps);

    D3D11_INPUT_ELEMENT_DESC ilDesc[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    ID3D11InputLayout *il = nullptr;
    device->CreateInputLayout(ilDesc, 2, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), &il);

    Vertex verts[3] = {
        { 0.0f,  0.65f, 1.0f, 0.25f, 0.25f, 1.0f},
        { 0.56f, -0.35f, 0.25f, 1.0f, 0.35f, 1.0f},
        {-0.56f, -0.35f, 0.25f, 0.55f, 1.0f, 1.0f},
    };
    D3D11_BUFFER_DESC vbd{sizeof(verts), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA vsd{verts, 0, 0};
    ID3D11Buffer *vb = nullptr;
    device->CreateBuffer(&vbd, &vsd, &vb);

    float cbData[4] = {0.0f, 800.0f / 480.0f, 0.0f, 0.0f};
    D3D11_BUFFER_DESC cbd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    ID3D11Buffer *cb = nullptr;
    device->CreateBuffer(&cbd, nullptr, &cb);

    ID3D11Texture2D *backbuf = nullptr;
    ID3D11RenderTargetView *rtv = nullptr;
    swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&backbuf);
    device->CreateRenderTargetView(backbuf, nullptr, &rtv);
    backbuf->Release();

    D3D11_VIEWPORT vp{0, 0, 800, 480, 0.0f, 1.0f};

    for (unsigned int frame = 0; ; frame++) {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto done;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        cbData[0] = frame * 0.03f;
        ctx->UpdateSubresource(cb, 0, nullptr, cbData, 0, 0);

        float bg[4] = {0.07f, 0.08f, 0.12f, 1.0f};
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->RSSetViewports(1, &vp);
        ctx->ClearRenderTargetView(rtv, bg);
        ctx->IASetInputLayout(il);
        UINT stride = sizeof(Vertex), offset = 0;
        ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->VSSetConstantBuffers(0, 1, &cb);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->Draw(3, 0);
        swapchain->Present(1, 0);
    }

done:
    cb->Release();
    vb->Release();
    il->Release();
    ps->Release();
    vs->Release();
    psBlob->Release();
    vsBlob->Release();
    rtv->Release();
    ctx->Release();
    device->Release();
    swapchain->Release();
    return 0;
}
EOF

"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang++" -O2 "$TEST_DIR/dx11_x64.cpp" -ld3d11 -ldxgi -lgdi32 -luser32 -o "$TEST_DIR/dx11_x64.exe"
adb push "$TEST_DIR/dx11_x64.exe" /sdcard/Download/
echo "=== Pushed Download/dx11_x64.exe (3D triangle) ==="
