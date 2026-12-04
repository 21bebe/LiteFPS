// テスト用: プライマリモニタにボーダレス全画面で描画し続ける
//   testapp.exe dx  [fps]   ... D3D11 (DXGI Presentイベント経路)
//   testapp.exe gl  [fps]   ... OpenGL (DxgKrnlイベント経路 = Vulkanと同じ)
// fps を指定すると Sleep で概ねその値に制限。Escで終了、10秒で自動終了。
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <GL/gl.h>
#include <cstring>
#include <mmsystem.h>
#include <cstdlib>
#include <cstdio>

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_KEYDOWN && w == VK_ESCAPE) { PostQuitMessage(0); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}

int main(int argc, char** argv) {
    bool gl = argc > 1 && !strcmp(argv[1], "gl");
    int limit = argc > 2 ? atoi(argv[2]) : 0;
    const char* outPath = argc > 3 ? argv[3] : nullptr;  // 実測FPSの書き出し先
    int measFrames = 0; LARGE_INTEGER ms0{}, ms1{};
    timeBeginPeriod(1);
    WNDCLASSA wc{}; wc.lpfnWndProc = Proc; wc.hInstance = GetModuleHandleA(nullptr); wc.lpszClassName = "lfps_test";
    wc.style = CS_OWNDC;
    RegisterClassA(&wc);
    int W = GetSystemMetrics(SM_CXSCREEN), H = GetSystemMetrics(SM_CYSCREEN);
    bool windowed = argc > 4 && !strcmp(argv[4], "win");  // ウィンドウモード (300,200 に 800x600)
    HWND hwnd = windowed
        ? CreateWindowExA(0, "lfps_test", gl ? "LiteFPS test GL" : "LiteFPS test DX11", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                          300, 200, 800, 600, nullptr, nullptr, wc.hInstance, nullptr)
        : CreateWindowExA(0, "lfps_test", gl ? "LiteFPS test GL" : "LiteFPS test DX11", WS_POPUP | WS_VISIBLE,
                          0, 0, W, H, nullptr, nullptr, wc.hInstance, nullptr);
    auto grabFocus = [&]() {  // フォアグラウンドロック回避: 前面スレッドに入力をアタッチ
        HWND f = GetForegroundWindow(); if (f == hwnd) return;
        DWORD ft = GetWindowThreadProcessId(f, nullptr), me = GetCurrentThreadId();
        AttachThreadInput(me, ft, TRUE); BringWindowToTop(hwnd); SetForegroundWindow(hwnd); AttachThreadInput(me, ft, FALSE);
        if (GetForegroundWindow() != hwnd) { keybd_event(VK_MENU, 0, 0, 0); SetForegroundWindow(hwnd); keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0); }
    };
    grabFocus();

    IDXGISwapChain* sc = nullptr; ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr; ID3D11RenderTargetView* rtv = nullptr;
    HDC dc = GetDC(hwnd);
    if (!gl) {
        DXGI_SWAP_CHAIN_DESC d{};
        d.BufferCount = 2; d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.OutputWindow = hwnd; d.SampleDesc.Count = 1; d.Windowed = TRUE; d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &sc, &dev, nullptr, &ctx))) return 1;
        ID3D11Texture2D* bb; sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
        dev->CreateRenderTargetView(bb, nullptr, &rtv); bb->Release();
    } else {
        PIXELFORMATDESCRIPTOR pfd{ sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
        SetPixelFormat(dc, ChoosePixelFormat(dc, &pfd), &pfd);
        wglMakeCurrent(dc, wglCreateContext(dc));
    }
    DWORD start = GetTickCount();
    LARGE_INTEGER f, t0, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    for (int frame = 0;; frame++) {
        MSG m;
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { if (m.message == WM_QUIT) return 0; DispatchMessageA(&m); }
        if (GetTickCount() - start > 10000) break;
        DWORD el = GetTickCount() - start;
        if (el >= 2000 && el < 6000) { if (!measFrames) QueryPerformanceCounter(&ms0); measFrames++; QueryPerformanceCounter(&ms1); }
        if (el >= 6000 && outPath && measFrames > 1) {
            FILE* fp = fopen(outPath, "w"); if (fp) { fprintf(fp, "%.1f\n", (measFrames - 1) * (double)f.QuadPart / (ms1.QuadPart - ms0.QuadPart)); fclose(fp); } outPath = nullptr; }
        if (frame % 30 == 0 && GetTickCount() - start < 3000) grabFocus();
        float c = (frame % 120) / 120.0f;
        if (!gl) {
            float col[4] = { 0.1f, c * 0.5f, 0.3f, 1 };
            ctx->OMSetRenderTargets(1, &rtv, nullptr); ctx->ClearRenderTargetView(rtv, col);
            sc->Present(0, 0);
        } else {
            glClearColor(0.3f, c * 0.5f, 0.1f, 1); glClear(GL_COLOR_BUFFER_BIT); SwapBuffers(dc);
        }
        if (limit > 0) {  // 簡易フレームリミッタ
            LONGLONG target = t0.QuadPart + (LONGLONG)(frame + 1) * f.QuadPart / limit;
            for (;;) { QueryPerformanceCounter(&t); LONGLONG rem = target - t.QuadPart; if (rem <= 0) break;
                if (rem * 1000 / f.QuadPart > 2) Sleep(1); }
        }
    }
    return 0;
}
