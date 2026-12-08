#include <Windows.h>
#include <TlHelp32.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <cmath>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <vector>
#include <initializer_list>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dwmapi.lib")

static constexpr const wchar_t* TARGET_PROCESS_NAME = L"RobloxPlayerBeta.exe";

// =========================================================================
// ⚠️ OFFSETS (អ្នកត្រូវយកលេខពិតពី Cheat Engine មកដាក់នៅទីនេះ)
// =========================================================================
static constexpr uintptr_t OFFSET_VISUAL_ENGINE = 0x0; // ឧទាហរណ៍: 0x67C2958
static constexpr uintptr_t OFFSET_VIEW_MATRIX   = 0x0; // ឧទាហរណ៍: 0x4D0
static constexpr uintptr_t OFFSET_FAKE_DATAMODEL= 0x0; // ឧទាហរណ៍: 0x67C2958
static constexpr uintptr_t OFFSET_DATAMODEL     = 0x0; // ឧទាហរណ៍: 0x1B8
static constexpr uintptr_t OFFSET_WORKSPACE     = 0x0; // ឧទាហរណ៍: 0x178

struct Config {
    bool  menuOpen          = true;
    bool  forceClickThrough = false;
    bool  demoTargets       = true;

    // Combat
    bool  aimbotEnabled     = false;
    bool  pullCursor        = true;
    float aimbotFov         = 250.0f;
    float smoothness        = 0.45f;

    // ESP
    bool  espEnabled        = true;
    bool  espBox            = true;
    int   espBoxMode        = 0; // 0 = 2D, 1 = 3D
    bool  espName           = true;
    bool  espDistance       = true;
    bool  espTracer         = false;
    bool  espRgb            = false;
    float espColor[3]       = { 1.0f, 0.2f, 0.2f };
    float maxDistance       = 1500.0f;
};

static Config g_Cfg;
static ID3D11Device*           g_pd3dDevice           = nullptr;
static ID3D11DeviceContext*    g_pd3dDeviceContext    = nullptr;
static IDXGISwapChain*         g_pSwapChain           = nullptr;
static ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

static DWORD     g_TargetPid  = 0;
static HANDLE    g_TargetProc = nullptr;
static uintptr_t g_BaseAddr   = 0;
static float     g_ViewMatrix[16] = { 0 };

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
    char  name[32] = "Player";
    Vec3  pos      { 0.0f, 0.0f, 0.0f };
    float distance = 0.0f;
    bool  isEnemy  = true;
};

static void SetWindowClickThrough(HWND hwnd, bool clickThrough) {
    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    LONG_PTR nextStyle = clickThrough ? (exStyle | WS_EX_TRANSPARENT) : (exStyle & ~WS_EX_TRANSPARENT);
    if (nextStyle != exStyle) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, nextStyle);
    }
}

static DWORD GetProcessIdByName(const wchar_t* procName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;

    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, procName) == 0) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

static uintptr_t GetModuleBaseAddress(DWORD pid, const wchar_t* modName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    uintptr_t base = 0;

    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, modName) == 0) {
                base = reinterpret_cast<uintptr_t>(me.modBaseAddr);
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return base;
}

static bool ReadBuffer(uintptr_t addr, void* dst, size_t size) {
    if (!g_TargetProc || addr == 0 || !dst || size == 0) return false;
    SIZE_T bytesRead = 0;
    return ReadProcessMemory(g_TargetProc, reinterpret_cast<LPCVOID>(addr), dst, size, &bytesRead) &&
           bytesRead == size;
}

template <typename T>
static bool ReadMem(uintptr_t addr, T& outVal) {
    return ReadBuffer(addr, &outVal, sizeof(T));
}

// ✅ ReadChain សម្រាប់អាន Pointer ច្រើនកម្រិត
template <typename T>
static T ReadChain(uintptr_t base, std::initializer_list<uintptr_t> offsets) {
    uintptr_t addr = base;
    for (uintptr_t offset : offsets) {
        if (!ReadMem<uintptr_t>(addr + offset, addr)) return T{};
    }
    T outVal;
    ReadMem<T>(addr, outVal);
    return outVal;
}

static void RefreshTargetProcess() {
    DWORD pid = GetProcessIdByName(TARGET_PROCESS_NAME);
    if (pid == 0) {
        if (g_TargetProc) { CloseHandle(g_TargetProc); g_TargetProc = nullptr; }
        g_TargetPid = 0;
        g_BaseAddr = 0;
        return;
    }

    if (pid != g_TargetPid || !g_TargetProc) {
        if (g_TargetProc) CloseHandle(g_TargetProc);
        g_TargetPid = pid;
        g_TargetProc = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
        g_BaseAddr = GetModuleBaseAddress(pid, TARGET_PROCESS_NAME);
    }
}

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

static void ReadPlayersFromMemory(std::vector<PlayerEntity>& outEntities) {
    if (!g_TargetProc || g_BaseAddr == 0) return;

    // ប្រសិនបើ Offsets ទាំងអស់ស្មើ 0 (មិនទាន់មាន) វានឹងរត់ទៅ Demo វិញ
    if (OFFSET_VISUAL_ENGINE == 0 || OFFSET_FAKE_DATAMODEL == 0) return;

    // --- ១. ទាញយក ViewMatrix ---
    uintptr_t visualEngine = ReadChain<uintptr_t>(g_BaseAddr, { OFFSET_VISUAL_ENGINE });
    if (visualEngine) {
        ReadBuffer(visualEngine + OFFSET_VIEW_MATRIX, g_ViewMatrix, sizeof(float) * 16);
    }

    // --- ២. ទាញយក DataModel ---
    uintptr_t fakeDataModel = ReadChain<uintptr_t>(g_BaseAddr, { OFFSET_FAKE_DATAMODEL });
    if (!fakeDataModel) return;
    uintptr_t dataModel = ReadChain<uintptr_t>(fakeDataModel, { OFFSET_DATAMODEL });
    if (!dataModel) return;

    // --- ៣. ទាញយក Workspace ---
    uintptr_t workspace = ReadChain<uintptr_t>(dataModel, { OFFSET_WORKSPACE });
    if (!workspace) return;

    // (នៅទីនេះ អ្នកត្រូវបន្ថែមកូដ Loop ដើម្បីអាន Player ពី Workspace ឬ Players service)
    // ព្រោះការអាន Array/Children ទាមទារ Pointer Path ជាក់លាក់
}

static void FillDemoState(float timeSec, float outMatrix[16], std::vector<PlayerEntity>& outEntities) {
    float m[16] = {
        0.012f, 0.0f,   0.0f,   0.0f,
        0.0f,   0.012f, 0.0f,   0.0f,
        0.0f,   0.0f,   0.001f, 0.0f,
        0.0f,   0.0f,   0.0f,   1.0f
    };
    memcpy(outMatrix, m, sizeof(m));

    outEntities.clear();

    PlayerEntity p1{};
    snprintf(p1.name, sizeof(p1.name), "Target_Alpha");
    p1.pos = { sinf(timeSec * 1.1f) * 18.0f, -8.0f + cosf(timeSec * 0.8f) * 5.0f, 10.0f };
    p1.distance = 85.0f;
    p1.isEnemy = true;

    PlayerEntity p2{};
    snprintf(p2.name, sizeof(p2.name), "Target_Beta");
    p2.pos = { cosf(timeSec * 0.9f) * 26.0f, 6.0f + sinf(timeSec * 1.3f) * 4.0f, 10.0f };
    p2.distance = 140.0f;
    p2.isEnemy = true;

    outEntities.push_back(p1);
    outEntities.push_back(p2);
}

static void ReadGameState(float timeSec, float outMatrix[16], std::vector<PlayerEntity>& outEntities) {
    outEntities.clear();
    memset(outMatrix, 0, sizeof(float) * 16);

    RefreshTargetProcess();

    if (g_TargetProc && g_BaseAddr != 0) {
        ReadPlayersFromMemory(outEntities);
        // ចម្លង ViewMatrix ដែលអានបានទៅឱ្យ outMatrix
        memcpy(outMatrix, g_ViewMatrix, sizeof(float) * 16);
    }

    // ប្រសិនបើគ្មាន Player ពិត (ឬ Offsets = 0) ហើយ Demo បើក វានឹងបង្ហាញ Demo
    if (outEntities.empty() && g_Cfg.demoTargets) {
        FillDemoState(timeSec, outMatrix, outEntities);
    }
}

static void RunAimbotPull(const std::vector<PlayerEntity>& entities, const float viewMatrix[16], int screenW, int screenH) {
    if (!g_Cfg.aimbotEnabled || !g_Cfg.pullCursor || g_Cfg.menuOpen) return;
    if (!(GetAsyncKeyState(VK_RBUTTON) & 0x8000)) return;

    float cx = screenW * 0.5f;
    float cy = screenH * 0.5f;
    float bestDist = g_Cfg.aimbotFov;
    Vec2 bestScreen{};
    bool found = false;

    for (const auto& p : entities) {
        if (!p.isEnemy || p.distance > g_Cfg.maxDistance) continue;
        Vec3 aimWorld = p.pos + Vec3{ 0.0f, 5.2f, 0.0f };
        Vec2 s{};
        if (!WorldToScreen(aimWorld, s, viewMatrix, screenW, screenH)) continue;

        float dist2D = hypotf(s.x - cx, s.y - cy);
        if (dist2D < bestDist) {
            bestDist = dist2D;
            bestScreen = s;
            found = true;
        }
    }

    if (found) {
        PullMouseRelative(bestScreen.x - cx, bestScreen.y - cy, g_Cfg.smoothness);
    }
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

static bool IsCursorInsideRect(const ImVec2& pos, const ImVec2& size) {
    POINT pt{};
    if (!GetCursorPos(&pt)) return false;
    float mx = static_cast<float>(pt.x);
    float my = static_cast<float>(pt.y);
    return (mx >= pos.x && mx <= pos.x + size.x && my >= pos.y && my <= pos.y + size.y);
}

void DrawMenu(bool& outHoverMenu) {
    outHoverMenu = false;
    if (!g_Cfg.menuOpen) return;

    ImGui::SetNextWindowSize(ImVec2(340, 460), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("OLIVER External [INSERT: Toggle | END: Exit]", &g_Cfg.menuOpen)) {
        ImVec2 winPos = ImGui::GetWindowPos();
        ImVec2 winSize = ImGui::GetWindowSize();
        outHoverMenu = IsCursorInsideRect(winPos, winSize) || ImGui::IsWindowFocused() || ImGui::IsAnyItemActive();

        ImGui::Text("PID: %lu | Base: 0x%llX", g_TargetPid, static_cast<unsigned long long>(g_BaseAddr));
        ImGui::Checkbox("Demo Targets (Test ESP & Pull)", &g_Cfg.demoTargets);
        ImGui::Checkbox("Force Click-Through", &g_Cfg.forceClickThrough);
        ImGui::Separator();

        if (ImGui::BeginTabBar("MainTabs")) {
            if (ImGui::BeginTabItem("Combat")) {
                ImGui::Checkbox("Aimbot (Hold RMB)", &g_Cfg.aimbotEnabled);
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
    }
    ImGui::End();
}

void DrawOverlay(float timeSec, const float viewMatrix[16], const std::vector<PlayerEntity>& entities, int screenW, int screenH) {
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    ImVec2 center(screenW * 0.5f, screenH * 0.5f);

    if (g_Cfg.aimbotEnabled) {
        draw->AddCircle(center, g_Cfg.aimbotFov, IM_COL32(90, 130, 255, 220), 64, 1.5f);
    }

    if (g_Cfg.espEnabled) {
        ImU32 col = ImGui::ColorConvertFloat4ToU32(GetActiveColor(timeSec));
        for (const auto& p : entities) {
            DrawPlayerEsp(draw, p, viewMatrix, screenW, screenH, col);
        }
    }
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);

    WNDCLASSEXW wc{ sizeof(WNDCLASSEXW), CS_CLASSDC, WndProc, 0L, 0L, hInstance, nullptr, nullptr, nullptr, nullptr, L"OliverOverlayClass", nullptr };
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW,
        wc.lpszClassName, L"OliverOverlay",
        WS_POPUP, 0, 0, screenW, screenH,
        nullptr, nullptr, wc.hInstance, nullptr
    );

    SetLayeredWindowAttributes(hwnd, RGB(0, 0, 0), 0, LWA_COLORKEY);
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

    float viewMatrix[16]{};
    std::vector<PlayerEntity> entities;
    bool hoverMenu = false;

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
        }

        bool shouldClickThrough = g_Cfg.forceClickThrough || !(g_Cfg.menuOpen && hoverMenu);
        SetWindowClickThrough(hwnd, shouldClickThrough);

        float timeSec = static_cast<float>(ImGui::GetTime());
        ReadGameState(timeSec, viewMatrix, entities);
        RunAimbotPull(entities, viewMatrix, screenW, screenH);

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        DrawOverlay(timeSec, viewMatrix, entities, screenW, screenH);
        DrawMenu(hoverMenu);

        ImGui::Render();
        const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clearColor);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        g_pSwapChain->Present(1, 0);
    }

    if (g_TargetProc) CloseHandle(g_TargetProc);
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}
