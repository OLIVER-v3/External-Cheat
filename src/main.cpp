#include <Windows.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <cmath>
#include <cstdio>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dwmapi.lib")

struct Config {
    bool  menuOpen       = true;
    // Combat
    bool  aimbotEnabled  = false;
    bool  pullCursor     = true;
    float aimbotFov      = 250.0f;
    float smoothness     = 0.45f;
    // ESP
    bool  espEnabled     = false;
    bool  espBox         = true;
    int   espBoxMode     = 0; // 0 = 2D, 1 = 3D
    bool  espName        = true;
    bool  espDistance    = true;
    bool  espTracer      = false;
    bool  espRgb         = false;
    float espColor[3]    = { 1.0f, 0.2f, 0.2f };
    float maxDistance    = 1500.0f;
};

static Config g_Cfg;
static ID3D11Device*           g_pd3dDevice           = nullptr;
static ID3D11DeviceContext*    g_pd3dDeviceContext    = nullptr;
static IDXGISwapChain*         g_pSwapChain           = nullptr;
static ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
        return true;

    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

void CreateRenderTarget() {
    ID3D11Texture2D* pBackBuffer = nullptr;
    g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));
    if (pBackBuffer) {
        g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
        pBackBuffer->Release();
    }
}

void CleanupRenderTarget() {
    if (g_mainRenderTargetView) {
        g_mainRenderTargetView->Release();
        g_mainRenderTargetView = nullptr;
    }
}

bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount                        = 2;
    sd.BufferDesc.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator   = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags                              = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage                        = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow                       = hWnd;
    sd.SampleDesc.Count                   = 1;
    sd.Windowed                           = TRUE;
    sd.SwapEffect                         = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    HRESULT res = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        featureLevelArray, 2, D3D11_SDK_VERSION, &sd,
        &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext
    );
    if (FAILED(res)) return false;

    CreateRenderTarget();
    return true;
}

void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_pSwapChain)        { g_pSwapChain->Release();        g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice)        { g_pd3dDevice->Release();        g_pd3dDevice = nullptr; }
}

ImVec4 GetActiveColor(float timeSec) {
    if (g_Cfg.espRgb) {
        float h = fmodf(timeSec * 0.25f, 1.0f);
        float r, g, b;
        ImGui::ColorConvertHSVtoRGB(h, 0.85f, 1.0f, r, g, b);
        return ImVec4(r, g, b, 1.0f);
    }
    return ImVec4(g_Cfg.espColor[0], g_Cfg.espColor[1], g_Cfg.espColor[2], 1.0f);
}

void DrawMenu() {
    if (!g_Cfg.menuOpen) return;

    ImGui::SetNextWindowSize(ImVec2(330, 390), ImGuiCond_FirstUseEver);
    ImGui::Begin("OLIVER External [INSERT: Toggle | END: Exit]", &g_Cfg.menuOpen);

    if (ImGui::BeginTabBar("MainTabs")) {
        if (ImGui::BeginTabItem("Combat")) {
            ImGui::Checkbox("Aimbot", &g_Cfg.aimbotEnabled);
            ImGui::Checkbox("Pull Cursor (SendInput)", &g_Cfg.pullCursor);
            ImGui::SliderFloat("Aimbot FOV", &g_Cfg.aimbotFov, 50.0f, 500.0f, "%.0f");
            ImGui::SliderFloat("Smoothness", &g_Cfg.smoothness, 0.05f, 1.0f, "%.2f");
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("ESP")) {
            ImGui::Checkbox("Enable ESP", &g_Cfg.espEnabled);
            ImGui::Checkbox("Box ESP", &g_Cfg.espBox);
            ImGui::RadioButton("2D Box", &g_Cfg.espBoxMode, 0);
            ImGui::SameLine();
            ImGui::RadioButton("3D Box", &g_Cfg.espBoxMode, 1);

            ImGui::Checkbox("Name ESP", &g_Cfg.espName);
            ImGui::Checkbox("Distance ESP", &g_Cfg.espDistance);
            ImGui::Checkbox("Tracer Line", &g_Cfg.espTracer);
            ImGui::SliderFloat("Max Distance", &g_Cfg.maxDistance, 200.0f, 3000.0f, "%.0f");

            ImGui::Separator();
            ImGui::Checkbox("RGB Rainbow Mode", &g_Cfg.espRgb);
            if (!g_Cfg.espRgb) {
                ImGui::ColorEdit3("Select Color", g_Cfg.espColor);
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::End();
}

void DrawOverlay(float timeSec) {
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    ImGuiIO& io = ImGui::GetIO();
    ImVec2 center(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);

    if (g_Cfg.aimbotEnabled) {
        draw->AddCircle(center, g_Cfg.aimbotFov, IM_COL32(90, 130, 255, 220), 64, 1.5f);
    }

    if (g_Cfg.espEnabled) {
        ImU32 col = ImGui::ColorConvertFloat4ToU32(GetActiveColor(timeSec));
        // ត្រង់នេះភ្ជាប់ Memory Reader + WorldToScreen របស់ហ្គេមគោលដៅ
        // ដើម្បីគូរ 2D/3D Box, Name, Distance, Tracer (គ្មាន HP bar)
        (void)col;
    }
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);

    WNDCLASSEXW wc{ sizeof(WNDCLASSEXW), CS_CLASSDC, WndProc, 0L, 0L, hInstance, nullptr, nullptr, nullptr, nullptr, L"OliverOverlayClass", nullptr };
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW,
        wc.lpszClassName, L"OliverOverlay",
        WS_POPUP, 0, 0, screenW, screenH,
        nullptr, nullptr, wc.hInstance, nullptr
    );

    SetLayeredWindowAttributes(hwnd, RGB(0, 0, 0), 255, LWA_ALPHA);
    MARGINS margins = { -1 };
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    bool running = true;
    while (running) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
            if (msg.message == WM_QUIT) running = false;
        }
        if (!running) break;

        if (GetAsyncKeyState(VK_END) & 1) break;
        if (GetAsyncKeyState(VK_INSERT) & 1) {
            g_Cfg.menuOpen = !g_Cfg.menuOpen;
            LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if (g_Cfg.menuOpen)
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle & ~WS_EX_TRANSPARENT);
            else
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle | WS_EX_TRANSPARENT);
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        float timeSec = static_cast<float>(ImGui::GetTime());
        DrawOverlay(timeSec);
        DrawMenu();

        ImGui::Render();
        const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clearColor);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        g_pSwapChain->Present(1, 0);
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}
