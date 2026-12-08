#include <Windows.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <cmath>
#include <cstdio>
#include <vector>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dwmapi.lib")

struct Config {
    bool  menuOpen      = true;

    // Combat
    bool  aimbotEnabled = false;
    bool  pullCursor    = true;
    float aimbotFov     = 250.0f;
    float smoothness    = 0.45f;

    // ESP
    bool  espEnabled    = false;
    bool  espBox        = true;
    int   espBoxMode    = 0; // 0 = 2D, 1 = 3D
    bool  espName       = true;
    bool  espDistance   = true;
    bool  espTracer     = false;
    bool  espRgb        = false;
    float espColor[3]   = { 1.0f, 0.2f, 0.2f };
    float maxDistance   = 1500.0f;
};

static Config g_Cfg;
static ID3D11Device*           g_pd3dDevice           = nullptr;
static ID3D11DeviceContext*    g_pd3dDeviceContext    = nullptr;
static IDXGISwapChain*         g_pSwapChain           = nullptr;
static ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    Vec3 operator+(const Vec3& rhs) const { return { x + rhs.x, y + rhs.y, z + rhs.z }; }
    Vec3 operator-(const Vec3& rhs) const { return { x - rhs.x, y - rhs.y, z - rhs.z }; }
};

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct PlayerEntity {
    const char* name     = "Player";
    Vec3        pos      { 0.0f, 0.0f, 0.0f };
    float       distance = 0.0f;
    bool        isEnemy  = true;
};

// ViewMatrix 4x4 (row-major 16 floats)
bool WorldToScreen(const Vec3& world, Vec2& outScreen, const float m[16], int screenW, int screenH) {
    float clipW = m[3] * world.x + m[7] * world.y + m[11] * world.z + m[15];
    if (clipW < 0.01f) return false;

    float clipX = m[0] * world.x + m[4] * world.y + m[8]  * world.z + m[12];
    float clipY = m[1] * world.x + m[5] * world.y + m[9]  * world.z + m[13];

    float ndcX = clipX / clipW;
    float ndcY = clipY / clipW;

    outScreen.x = (screenW * 0.5f) * (1.0f + ndcX);
    outScreen.y = (screenH * 0.5f) * (1.0f - ndcY);
    return true;
}

void PullMouseRelative(float dx, float dy, float smoothness) {
    int moveX = static_cast<int>(dx * smoothness * 0.5f);
    int moveY = static_cast<int>(dy * smoothness * 0.5f);
    if (moveX == 0 && moveY == 0) return;

    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = moveX;
    input.mi.dy = moveY;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &input, sizeof(INPUT));
}

static void DrawPlayerEsp(ImDrawList* draw, const PlayerEntity& p, const float viewMatrix[16], int screenW, int screenH, ImU32 col) {
    if (p.distance > g_Cfg.maxDistance) return;

    Vec2 feet2D{}, head2D{};
    Vec3 headWorld = p.pos + Vec3{ 0.0f, 6.0f, 0.0f };
    if (!WorldToScreen(p.pos, feet2D, viewMatrix, screenW, screenH)) return;
    if (!WorldToScreen(headWorld, head2D, viewMatrix, screenW, screenH)) return;

    float boxH = fabsf(feet2D.y - head2D.y);
    if (boxH < 2.0f) return;
    float boxW = boxH * 0.55f;
    float left = head2D.x - boxW * 0.5f;
    float top  = head2D.y;

    if (g_Cfg.espBox) {
        if (g_Cfg.espBoxMode == 1) {
            // 3D Box (8 corners, 12 edges)
            float hx = 1.6f, hy = 3.0f, hz = 1.6f;
            Vec3 corners3D[8] = {
                { p.pos.x - hx, p.pos.y + hy * 2.0f, p.pos.z - hz },
                { p.pos.x + hx, p.pos.y + hy * 2.0f, p.pos.z - hz },
                { p.pos.x + hx, p.pos.y + hy * 2.0f, p.pos.z + hz },
                { p.pos.x - hx, p.pos.y + hy * 2.0f, p.pos.z + hz },
                { p.pos.x - hx, p.pos.y,               p.pos.z - hz },
                { p.pos.x + hx, p.pos.y,               p.pos.z - hz },
                { p.pos.x + hx, p.pos.y,               p.pos.z + hz },
                { p.pos.x - hx, p.pos.y,               p.pos.z + hz },
            };

            Vec2 s[8]{};
            bool allOk = true;
            for (int i = 0; i < 8; ++i) {
                if (!WorldToScreen(corners3D[i], s[i], viewMatrix, screenW, screenH)) {
                    allOk = false;
                    break;
                }
            }
            if (allOk) {
                static const int edges[12][2] = {
                    {0,1},{1,2},{2,3},{3,0},
                    {4,5},{5,6},{6,7},{7,4},
                    {0,4},{1,5},{2,6},{3,7}
                };
                for (int e = 0; e < 12; ++e) {
                    draw->AddLine(ImVec2(s[edges[e][0]].x, s[edges[e][0]].y),
                                  ImVec2(s[edges[e][1]].x, s[edges[e][1]].y), col, 1.4f);
                }
            }
        } else {
            // 2D Box
            draw->AddRect(ImVec2(left, top), ImVec2(left + boxW, top + boxH), col, 0.0f, 0, 1.3f);
        }
    }

    if (g_Cfg.espName) {
        ImVec2 textSize = ImGui::CalcTextSize(p.name);
        draw->AddText(ImVec2(head2D.x - textSize.x * 0.5f, top - textSize.y - 3.0f),
                      IM_COL32(255, 255, 255, 255), p.name);
    }

    if (g_Cfg.espDistance) {
        char distBuf[32];
        snprintf(distBuf, sizeof(distBuf), "[%.0fm]", p.distance);
        ImVec2 dSize = ImGui::CalcTextSize(distBuf);
        draw->AddText(ImVec2(head2D.x - dSize.x * 0.5f, feet2D.y + 3.0f),
                      IM_COL32(220, 220, 235, 255), distBuf);
    }

    if (g_Cfg.espTracer) {
        draw->AddLine(ImVec2(screenW * 0.5f, static_cast<float>(screenH)),
                      ImVec2(feet2D.x, feet2D.y), col, 1.0f);
    }
}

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
        featureLevelArray, 2, D3D_SDK_VERSION, &sd,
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

void DrawOverlay(float timeSec, int screenW, int screenH) {
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    ImVec2 center(screenW * 0.5f, screenH * 0.5f);

    if (g_Cfg.aimbotEnabled) {
        draw->AddCircle(center, g_Cfg.aimbotFov, IM_COL32(90, 130, 255, 220), 64, 1.5f);
    }

    if (g_Cfg.espEnabled) {
        ImU32 col = ImGui::ColorConvertFloat4ToU32(GetActiveColor(timeSec));

        // ភ្ជាប់ viewMatrix[16] និង entities ដែលអានបានពី memory របស់ហ្គេមគោលដៅ
        static const float identityMatrix[16] = {
            1.f, 0.f, 0.f, 0.f,
            0.f, 1.f, 0.f, 0.f,
            0.f, 0.f, 1.f, 0.f,
            0.f, 0.f, 0.f, 1.f
        };
        std::vector<PlayerEntity> entities;

        for (const auto& p : entities) {
            DrawPlayerEsp(draw, p, identityMatrix, screenW, screenH, col);
        }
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
        DrawOverlay(timeSec, screenW, screenH);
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
