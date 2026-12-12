// KTVR - Hooks in die KT Engine (WRC9.exe)
//
// Grundlage (aus der Analyse von WRC9.exe, Build vom 05.03.2021):
//  * Die EXE exportiert ihre Engine-Funktionen mit vollen C++-Namen. Wir holen sie per
//    GetProcAddress, also ohne Byte-Signaturen und ohne feste Adressen.
//  * Renderer::DoUpdate baut jedes Frame die Hauptansicht mit ViewContext::InitFromCamera.
//  * RenderLoop::RestoreAfterCulling und der Cockpit-"Front Pass" setzen danach eigene
//    Projektionen per ViewContext::SetProjection (Front Pass mit eigenem FOV).
//  * Projektion: Spaltenvektoren, row-major gespeichert, w = -z. Das Spiel addiert
//    seinen Projektions-Offset (TAA-Jitter, Ansel) auf m[2] und m[6].
#include "engine.h"
#include "common.h"
#include "stereo.h"
#include "xr_runtime.h"
#include "vrmath.h"
#include <MinHook.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <mutex>
#include <deque>
#include <atomic>
#include <cmath>
#include <cstring>

#if defined(_MSC_VER)
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)
#define KTVR_RETURN_ADDRESS() _ReturnAddress()
#else // MinGW / Clang
#define KTVR_RETURN_ADDRESS() __builtin_return_address(0)
#endif

namespace ktvr {

// ---------------------------------------------------------------------------
// Frame-Uebergabe Spiel-Thread -> Present
// ---------------------------------------------------------------------------
static std::mutex g_queueMutex;
static std::deque<FrameRecord> g_queue;

void PushCompletedFrame(const FrameRecord& r) {
    std::lock_guard<std::mutex> l(g_queueMutex);
    g_queue.push_back(r);
    while (g_queue.size() > 4) g_queue.pop_front();
}
bool TakeFrameForPresent(FrameRecord& out) {
    std::lock_guard<std::mutex> l(g_queueMutex);
    if (g_queue.empty()) return false;
    out = g_queue.front();
    g_queue.pop_front();
    return true;
}

namespace engine {
namespace {

// ---------------------------------------------------------------------------
// Engine-Symbole (MSVC-Namen aus der Export-Tabelle von WRC9.exe)
// ---------------------------------------------------------------------------
namespace sym {
const char* InitFromCamera    = "?InitFromCamera@ViewContext@Graphics@PlayAll@@QEAAXPEBVCamera@23@AEBUViewport@23@AEBVVector2@Math@3@@Z";
const char* SetProjection     = "?SetProjection@ViewContext@Graphics@PlayAll@@QEAAXAEBVMatrix44@Math@3@@Z";
const char* SetViewProjection = "?SetViewProjection@ViewContext@Graphics@PlayAll@@QEAAXAEBVMatrix44@Math@3@0@Z";
const char* GetView           = "?GetView@ViewContext@Graphics@PlayAll@@QEBAAEBVMatrix44@Math@3@H@Z";
const char* GetProjection     = "?GetProjection@ViewContext@Graphics@PlayAll@@QEBAAEBVMatrix44@Math@3@H@Z";
// WRC 9: Parameter "unsigned int" (I), V-Rally 4: "unsigned long" (K)
const char* RendererDoUpdate[] = {
    "?DoUpdate@Renderer@Game@PlayAll@@IEAAHPEAVGameContext@23@I@Z",
    "?DoUpdate@Renderer@Game@PlayAll@@IEAAHPEAVGameContext@23@K@Z" };
const char* RenderOneFrame    = "?RenderOneFrame@GameContext@Game@PlayAll@@QEAAHXZ";
const char* PushTimeFactor    = "?PushTimeFactor@GameContext@Game@PlayAll@@QEAAXM@Z";
const char* PopTimeFactor     = "?PopTimeFactor@GameContext@Game@PlayAll@@QEAAXXZ";
const char* GetTimeFactor     = "?GetTimeFactor@GameContext@Game@PlayAll@@QEBAMXZ";
// Cockpit-Pass: liefert true nur bei Innen-/Fahrerkameras (nicht in Menues, Intros, TV-Kameras)
const char* SetupZFront       = "?SetupZFrontViewContext@RenderLoop@Graphics@PlayAll@@QEAA_NAEAVRenderContext@23@@Z";
}

using Fn_InitFromCamera    = void(*)(void* vc, const void* cam, const void* viewport, const float* projOffset);
using Fn_SetProjection     = void(*)(void* vc, const float* proj);
using Fn_SetViewProjection = void(*)(void* vc, const float* view, const float* proj);
using Fn_GetMatrix         = const float* (*)(const void* vc, int eye);
using Fn_RenderOneFrame    = int(*)(void* gc);
using Fn_PushTimeFactor    = void(*)(void* gc, float f);
using Fn_PopTimeFactor     = void(*)(void* gc);
using Fn_GetTimeFactor     = float(*)(const void* gc);
using Fn_SetupZFront       = bool(*)(void* renderLoop, void* renderContext);
using Fn_Present           = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Fn_Present1          = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

Fn_InitFromCamera    o_InitFromCamera = nullptr;
Fn_SetProjection     o_SetProjection = nullptr;
Fn_RenderOneFrame    o_RenderOneFrame = nullptr;
Fn_Present           o_Present = nullptr;
Fn_Present1          o_Present1 = nullptr;
Fn_SetViewProjection f_SetViewProjection = nullptr;
Fn_GetMatrix         f_GetView = nullptr;
Fn_GetMatrix         f_GetProjection = nullptr;
Fn_PushTimeFactor    f_PushTimeFactor = nullptr;
Fn_PopTimeFactor     f_PopTimeFactor = nullptr;
Fn_GetTimeFactor     f_GetTimeFactor = nullptr;
Fn_SetupZFront       o_SetupZFront = nullptr;
DWORD64              g_doUpdateBegin = 0;

// Zeitpunkt (ms), zu dem der Cockpit-Pass zuletzt aktiv war. Kann aus dem Render-Thread kommen.
std::atomic<int64_t> g_frontPassMs{ -1000000 };
constexpr int64_t kFrontPassHoldMs = 300; // so lange nach dem letzten Cockpit-Pass gilt "faehrt noch"

int64_t NowMs() { return (int64_t)GetTickCount64(); }

enum class Mode { Auto = 0, ForceVR = 1, ForceScreen = 2 };
const char* ModeName(Mode m) {
    switch (m) { case Mode::Auto: return "Automatisch"; case Mode::ForceVR: return "Immer VR"; default: return "Immer Leinwand"; }
}

// ---------------------------------------------------------------------------
// Zustand des aktuellen Spiel-Frames (nur Spiel-Thread)
// ---------------------------------------------------------------------------
FrameRecord g_cur;
bool        g_curConsumed = false;
bool        g_inRenderOneFrame = false;
DWORD       g_gameThread = 0;
uint64_t    g_frameSerial = 0;
int         g_nextEye = 0;
Mode        g_mode = Mode::Auto;
bool        g_wasStereo = false;
bool        g_recenterRequested = false;
bool        g_firstDriveCentered = false;
bool        g_centerValid = false;
vrm::Pose   g_center;                    // Referenz fuer "geradeaus" (nur Gier + Position)

// Views, die in diesem Frame auf ein Auge umgestellt wurden (Erkennung von Kopien, z.B. Front Pass)
constexpr int kMaxEyeViews = 8;
float g_eyeViews[kMaxEyeViews][16];
int   g_eyeViewCount = 0;
std::mutex g_eyeViewMutex;

// Laufzeitfunktion (pdata) zu einer Adresse, verkettete Eintraege aufloesen
DWORD64 PrimaryFunctionBegin(DWORD64 addr) {
    DWORD64 base = 0;
    PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(addr, &base, nullptr);
    for (int guard = 0; rf && guard < 8; ++guard) {
        auto* unwind = reinterpret_cast<const BYTE*>(base + rf->UnwindData);
        BYTE flags = unwind[0] >> 3;
        if (!(flags & UNW_FLAG_CHAININFO)) break;
        BYTE codeCount = unwind[2];
        size_t off = 4 + ((codeCount + 1) & ~1) * 2;
        rf = reinterpret_cast<PRUNTIME_FUNCTION>(const_cast<BYTE*>(unwind) + off);
    }
    return rf ? base + rf->BeginAddress : 0;
}

bool CalledFromDoUpdate(void* ret) {
    static thread_local DWORD64 lastRet = 0;
    static thread_local bool lastResult = false;
    DWORD64 r = reinterpret_cast<DWORD64>(ret);
    if (r == lastRet) return lastResult;
    lastRet = r;
    lastResult = (PrimaryFunctionBegin(r) == g_doUpdateBegin);
    return lastResult;
}

// ---------------------------------------------------------------------------
// Augen-Daten fuer den naechsten Frame bestimmen
// ---------------------------------------------------------------------------
void HandleHotkeys() {
    static bool prevToggle = false, prevRecenter = false;
    bool t = (GetAsyncKeyState(g_cfg.toggleKey) & 0x8000) != 0;
    bool r = (GetAsyncKeyState(g_cfg.recenterKey) & 0x8000) != 0;
    if (t && !prevToggle) {
        g_mode = (Mode)(((int)g_mode + 1) % 3); // Auto -> Immer VR -> Immer Leinwand -> Auto
        Log("Modus: %s", ModeName(g_mode));
    }
    if (r && !prevRecenter) g_recenterRequested = true;
    prevToggle = t; prevRecenter = r;
}

// Soll dieser Frame in VR (Kopf-Kamera) laufen?
bool WantStereo(void* gc) {
    if (g_mode == Mode::ForceVR) return true;
    if (g_mode == Mode::ForceScreen) return false;
    // Automatisch: Cockpit-Pass kuerzlich aktiv und Spiel nicht pausiert.
    // (KTUGuiManager::PauseGame setzt den Zeitfaktor der Engine auf 0.)
    bool driving = NowMs() - g_frontPassMs.load() < kFrontPassHoldMs;
    bool paused = f_GetTimeFactor(gc) <= 0.0f;
    return driving && !paused;
}

void Recenter(const vrm::Pose& head, const char* why) {
    g_center = { vrm::YawOnly(head.q), head.p };
    g_centerValid = true;
    g_recenterRequested = false;
    Log("Neu zentriert (%s).", why);
}

void BeginGameFrame(void* gc) {
    g_cur = FrameRecord{};
    g_cur.serial = ++g_frameSerial;
    g_curConsumed = false;
    {
        std::lock_guard<std::mutex> l(g_eyeViewMutex);
        g_eyeViewCount = 0;
    }
    if (!xr::IsSessionRunning()) return;
    LatestViews v = xr::GetLatestViews();
    if (!v.valid) return;

    vrm::Pose head{ { v.headQ[0], v.headQ[1], v.headQ[2], v.headQ[3] }, { v.headP[0], v.headP[1], v.headP[2] } };
    if (xr::ConsumeRecenterEvent()) Recenter(head, "Headset-Taste");
    if (g_recenterRequested) Recenter(head, "Taste");
    if (!g_centerValid) Recenter(head, "Start");

    const bool stereo = WantStereo(gc);
    if (stereo != g_wasStereo) {
        Log("Wechsel zu %s", stereo ? "VR-Kamera" : "Leinwand");
        g_wasStereo = stereo;
        g_nextEye = 0; // Augenpaar immer links beginnen
        if (stereo && g_cfg.recenterOnFirstDrive && !g_firstDriveCentered) {
            Recenter(head, "erstes Losfahren");
            g_firstDriveCentered = true;
        }
    }

    if (!stereo) {
        // Leinwand vor dem Spieler, ausgerichtet an der Zentrierung
        vrm::Pose screen = vrm::Mul(g_center, vrm::Pose{ {}, { 0, 0, -g_cfg.screenDistance } });
        g_cur.screen = true;
        g_cur.screenQ[0] = screen.q.x; g_cur.screenQ[1] = screen.q.y;
        g_cur.screenQ[2] = screen.q.z; g_cur.screenQ[3] = screen.q.w;
        g_cur.screenP[0] = screen.p.x; g_cur.screenP[1] = screen.p.y; g_cur.screenP[2] = screen.p.z;
        return;
    }

    const int eye = g_nextEye;
    g_nextEye ^= 1;

    vrm::Pose raw{ { v.eyeQ[eye][0], v.eyeQ[eye][1], v.eyeQ[eye][2], v.eyeQ[eye][3] },
                   { v.eyeP[eye][0], v.eyeP[eye][1], v.eyeP[eye][2] } };
    vrm::Pose centerInv = vrm::Inverse(g_center);
    vrm::Pose rel = vrm::Mul(centerInv, raw);
    if (!g_cfg.positionalTracking) {
        // Nur Augenabstand behalten, Kopfposition ignorieren
        vrm::Pose relHead = vrm::Mul(centerInv, head);
        rel.p = rel.p - relHead.p;
    }
    rel.p = rel.p * g_cfg.worldScale;

    g_cur.stereo = true;
    g_cur.eye = eye;
    for (int i = 0; i < 4; ++i) { g_cur.poseQ[i] = v.eyeQ[eye][i]; g_cur.fov[i] = v.fov[eye][i]; }
    for (int i = 0; i < 3; ++i) g_cur.poseP[i] = v.eyeP[eye][i];
    g_cur.invEye = vrm::FromPose(vrm::Inverse(rel));
    g_cur.proj = vrm::ProjFromFov(v.fov[eye][0], v.fov[eye][1], v.fov[eye][2], v.fov[eye][3]);
    if (g_cfg.flipOffsetSign) { g_cur.proj.p02 = -g_cur.proj.p02; g_cur.proj.p12 = -g_cur.proj.p12; }
}

// Ersetzt die Frustum-Form, behaelt Tiefen-Terme und Spiel-Offset (TAA-Jitter) bei.
// Rueckgabe false: nicht anwenden (Ortho-Projektion oder bereits angepasst).
bool PatchProjection(float* p) {
    if (std::fabs(p[14] + 1.0f) > 1e-4f) return false; // keine Perspektive (m[3][2] != -1)
    if (p[0] == g_cur.proj.p00 && p[5] == g_cur.proj.p11) return false; // schon VR-Projektion
    p[0] = g_cur.proj.p00;
    p[5] = g_cur.proj.p11;
    p[2] += g_cur.proj.p02;
    p[6] += g_cur.proj.p12;
    return true;
}

bool IsEyeView(const float* view) {
    std::lock_guard<std::mutex> l(g_eyeViewMutex);
    for (int i = 0; i < g_eyeViewCount; ++i)
        if (memcmp(g_eyeViews[i], view, sizeof(float) * 16) == 0) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Hooks
// ---------------------------------------------------------------------------
void Hook_InitFromCamera(void* vc, const void* cam, const void* viewport, const float* projOffset) {
    o_InitFromCamera(vc, cam, viewport, projOffset);
    const bool fromDoUpdate = CalledFromDoUpdate(KTVR_RETURN_ADDRESS());

    // Einmalige Diagnose: bestaetigt Matrix-Layout auch bei Spielen, deren Code
    // nur zur Laufzeit lesbar ist (z.B. V-Rally 4 mit Steam-Huelle).
    static bool diagDone = false;
    if (fromDoUpdate && !diagDone) {
        diagDone = true;
        const float* p = f_GetProjection(vc, 0);
        Log("Diagnose Projektion: m00=%.4f m11=%.4f m02=%.5f m12=%.5f m22=%.5f m23=%.5f m32=%.3f m33=%.3f",
            p[0], p[5], p[2], p[6], p[10], p[11], p[14], p[15]);
        Log("Diagnose: %s", std::fabs(p[14] + 1.f) < 1e-4f && p[15] == 0.f
            ? "Layout wie WRC 9 (Spaltenvektoren, w = -z) - passt."
            : "Layout WEICHT AB - VR-Projektion wird nicht angewendet. Bitte Log schicken.");
    }
    if (!g_cur.stereo || !fromDoUpdate) return;

    vrm::Mat4 view, proj;
    memcpy(view.m, f_GetView(vc, 0), sizeof(view.m));
    memcpy(proj.m, f_GetProjection(vc, 0), sizeof(proj.m));

    vrm::Mat4 eyeView = vrm::Mul(g_cur.invEye, view);
    PatchProjection(proj.m);
    f_SetViewProjection(vc, eyeView.m, proj.m);

    std::lock_guard<std::mutex> l(g_eyeViewMutex);
    if (g_eyeViewCount < kMaxEyeViews)
        memcpy(g_eyeViews[g_eyeViewCount++], f_GetView(vc, 0), sizeof(float) * 16);
}

void Hook_SetProjection(void* vc, const float* proj) {
    if (g_cur.stereo && proj && IsEyeView(f_GetView(vc, 0))) {
        float p[16];
        memcpy(p, proj, sizeof(p));
        if (PatchProjection(p)) { o_SetProjection(vc, p); return; }
    }
    o_SetProjection(vc, proj);
}

bool Hook_SetupZFront(void* renderLoop, void* renderContext) {
    bool r = o_SetupZFront(renderLoop, renderContext);
    if (r) g_frontPassMs.store(NowMs());
    return r;
}

bool HookPresentFromDummy();

int Hook_RenderOneFrame(void* gc) {
    static bool presentHooked = false;
    if (!presentHooked) {
        presentHooked = true;
        if (!HookPresentFromDummy()) Log("Present-Hook fehlgeschlagen, VR inaktiv.");
    }
    g_gameThread = GetCurrentThreadId();
    HandleHotkeys();
    BeginGameFrame(gc);

    const bool wrapTime = g_cur.stereo && g_cfg.syncedAfr;
    if (wrapTime) {
        // Linkes Auge: Welt rueckt um (fast) zwei Frames vor; rechtes Auge: Welt steht.
        float right = g_cfg.syncedAfrRightFactor;
        f_PushTimeFactor(gc, g_cur.eye == 0 ? 2.0f - right : right);
    }
    g_inRenderOneFrame = true;
    int r = o_RenderOneFrame(gc);
    g_inRenderOneFrame = false;
    if (wrapTime) f_PopTimeFactor(gc);

    if (!g_curConsumed) PushCompletedFrame(g_cur);
    return r;
}

// Present kann im Spiel-Thread innerhalb von RenderOneFrame laufen oder (Double-Buffering)
// spaeter in einem Render-Thread. Beides wird hier abgedeckt.
bool FrameForThisPresent(FrameRecord& rec) {
    if (g_inRenderOneFrame && GetCurrentThreadId() == g_gameThread && !g_curConsumed) {
        g_curConsumed = true;
        rec = g_cur;
        return true;
    }
    return TakeFrameForPresent(rec);
}

HRESULT STDMETHODCALLTYPE Hook_Present(IDXGISwapChain* sc, UINT sync, UINT flags) {
    if (flags & DXGI_PRESENT_TEST) return o_Present(sc, sync, flags);
    FrameRecord rec;
    bool have = FrameForThisPresent(rec);
    bool skip = xr::OnPresent(sc, have ? &rec : nullptr);
    if (skip) return S_OK;
    if (xr::IsSessionRunning()) sync = 0; // Takt kommt von xrWaitFrame
    return o_Present(sc, sync, flags);
}

HRESULT STDMETHODCALLTYPE Hook_Present1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* pp) {
    if (flags & DXGI_PRESENT_TEST) return o_Present1(sc, sync, flags, pp);
    FrameRecord rec;
    bool have = FrameForThisPresent(rec);
    bool skip = xr::OnPresent(sc, have ? &rec : nullptr);
    if (skip) return S_OK;
    if (xr::IsSessionRunning()) sync = 0;
    return o_Present1(sc, sync, flags, pp);
}

// Vtable von IDXGISwapChain ueber eine kurzlebige Dummy-Swapchain ermitteln.
bool HookPresentFromDummy() {
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"KTVR_Dummy";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return false;

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* sc = nullptr; ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &ctx);
    if (FAILED(hr))
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
            D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &ctx);
    bool ok = false;
    if (SUCCEEDED(hr) && sc) {
        void** vt = *reinterpret_cast<void***>(sc);
        ok = MH_CreateHook(vt[8], (void*)&Hook_Present, (void**)&o_Present) == MH_OK
          && MH_EnableHook(vt[8]) == MH_OK;
        IDXGISwapChain1* sc1 = nullptr;
        if (SUCCEEDED(sc->QueryInterface(__uuidof(IDXGISwapChain1), (void**)&sc1)) && sc1) {
            void** vt1 = *reinterpret_cast<void***>(sc1);
            if (MH_CreateHook(vt1[22], (void*)&Hook_Present1, (void**)&o_Present1) == MH_OK)
                MH_EnableHook(vt1[22]);
            sc1->Release();
        }
    }
    if (sc) sc->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    Log("Present-Hook: %s", ok ? "OK" : "FEHLER");
    return ok;
}

template <class T>
bool Resolve(T& out, const char* name) {
    out = reinterpret_cast<T>(GetProcAddress(GetModuleHandleW(nullptr), name));
    if (!out) Log("Symbol nicht gefunden: %s", name);
    return out != nullptr;
}

template <class T>
bool HookExport(const char* name, void* detour, T& original) {
    void* target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), name));
    if (!target) { Log("Hook-Ziel nicht gefunden: %s", name); return false; }
    if (MH_CreateHook(target, detour, reinterpret_cast<void**>(&original)) != MH_OK) { Log("MH_CreateHook fehlgeschlagen: %s", name); return false; }
    if (MH_EnableHook(target) != MH_OK) { Log("MH_EnableHook fehlgeschlagen: %s", name); return false; }
    return true;
}

} // namespace

bool InstallHooks() {
    bool ok = true;
    ok &= Resolve(f_SetViewProjection, sym::SetViewProjection);
    ok &= Resolve(f_GetView, sym::GetView);
    ok &= Resolve(f_GetProjection, sym::GetProjection);
    ok &= Resolve(f_PushTimeFactor, sym::PushTimeFactor);
    ok &= Resolve(f_PopTimeFactor, sym::PopTimeFactor);
    ok &= Resolve(f_GetTimeFactor, sym::GetTimeFactor);
    void* doUpdate = nullptr;
    for (const char* n : sym::RendererDoUpdate)
        if (!doUpdate) doUpdate = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), n));
    if (!doUpdate) { Log("Symbol nicht gefunden: Renderer::DoUpdate"); ok = false; }
    if (!ok) { Log("Nicht alle Engine-Symbole gefunden. Unbekannte Spielversion?"); return false; }
    g_doUpdateBegin = PrimaryFunctionBegin(reinterpret_cast<DWORD64>(doUpdate));

    if (MH_Initialize() != MH_OK) { Log("MinHook-Initialisierung fehlgeschlagen"); return false; }
    ok &= HookExport(sym::InitFromCamera, (void*)&Hook_InitFromCamera, o_InitFromCamera);
    ok &= HookExport(sym::SetProjection, (void*)&Hook_SetProjection, o_SetProjection);
    ok &= HookExport(sym::RenderOneFrame, (void*)&Hook_RenderOneFrame, o_RenderOneFrame);
    ok &= HookExport(sym::SetupZFront, (void*)&Hook_SetupZFront, o_SetupZFront);
    g_mode = (Mode)g_cfg.startMode;
    Log("Start-Modus: %s", ModeName(g_mode));
    Log("Engine-Hooks: %s", ok ? "OK" : "FEHLER");
    return ok;
}

// ---------------------------------------------------------------------------
// Verzoegertes Installieren fuer EXEs mit Steam-Huelle (SteamStub, Abschnitt .bind):
// Deren Code ist bis zum Programmstart verschluesselt. Wir aendern daran nichts, sondern
// warten, bis das Spiel sich wie gewohnt selbst entschluesselt hat, und setzen erst dann die Hooks.
// ---------------------------------------------------------------------------
bool EntryOutsideText() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    DWORD ep = nt->OptionalHeader.AddressOfEntryPoint;
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (ep >= sec->VirtualAddress && ep < sec->VirtualAddress + sec->Misc.VirtualSize) {
            char name[9] = {}; memcpy(name, sec->Name, 8);
            Log("Einstiegspunkt liegt in Abschnitt '%s'", name);
            return strcmp(name, ".text") != 0;
        }
    }
    return false;
}

// Eine Steam-Huelle kann mit oder ohne Verschluesselung vorliegen:
// WRC 9 (Steam) hat .bind, aber lesbaren Code; V-Rally 4 (Steam) hat verschluesselten Code.
// Entscheidend ist also, ob .text gerade wie Zufallsdaten aussieht (Entropie ~8 Bit/Byte).
bool TextLooksEncrypted() {
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        char name[9] = {}; memcpy(name, sec->Name, 8);
        if (strcmp(name, ".text") != 0) continue;
        size_t size = sec->Misc.VirtualSize;
        if (size > (4u << 20)) size = 4u << 20;
        if (size < 4096) return false;
        static unsigned counts[256];
        memset(counts, 0, sizeof(counts));
        const BYTE* p = base + sec->VirtualAddress;
        for (size_t j = 0; j < size; j += 4096) { // seitenweise lesen, unlesbare Seiten ueberspringen
            BYTE page[4096];
            SIZE_T n = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), p + j, page, sizeof(page), &n)) continue;
            for (SIZE_T k = 0; k < n; ++k) counts[page[k]]++;
        }
        double total = 0, h = 0;
        for (unsigned c : counts) total += c;
        if (total < 4096) return false;
        for (unsigned c : counts) if (c) { double q = c / total; h -= q * std::log2(q); }
        Log("Entropie des Programmcodes: %.2f Bit/Byte", h);
        return h > 7.5;
    }
    return false;
}

constexpr size_t kProbeBytes = 32;
BYTE  g_probeSnap[2][kProbeBytes];
const BYTE* g_probeAddr[2] = { nullptr, nullptr };

bool ReadSelf(const BYTE* addr, BYTE* out) {
    SIZE_T n = 0;
    return ReadProcessMemory(GetCurrentProcess(), addr, out, kProbeBytes, &n) && n == kProbeBytes;
}

DWORD WINAPI DeferredInstallThread(LPVOID) {
    const DWORD start = GetTickCount();
    BYTE cur[2][kProbeBytes], prev[2][kProbeBytes];
    bool havePrev = false;
    while (GetTickCount() - start < 180000) { // max. 3 Minuten warten
        bool readable = ReadSelf(g_probeAddr[0], cur[0]) && ReadSelf(g_probeAddr[1], cur[1]);
        bool changed = readable
            && memcmp(cur[0], g_probeSnap[0], kProbeBytes) != 0
            && memcmp(cur[1], g_probeSnap[1], kProbeBytes) != 0;
        if (changed && havePrev && memcmp(cur, prev, sizeof(cur)) == 0) {
            Log("Spiel gestartet (nach %lu ms), setze Hooks.", GetTickCount() - start);
            InstallHooks();
            return 0;
        }
        if (changed) { memcpy(prev, cur, sizeof(cur)); havePrev = true; Sleep(250); }
        else { havePrev = false; Sleep(5); }
    }
    Log("Spiel nicht rechtzeitig gestartet (Zeitlimit). VR bleibt inaktiv.");
    return 0;
}

bool Install() {
    if (!EntryOutsideText()) return InstallHooks();
    if (!TextLooksEncrypted()) {
        Log("Spielcode direkt lesbar: Hooks werden sofort gesetzt.");
        return InstallHooks();
    }
    HMODULE exe = GetModuleHandleW(nullptr);
    g_probeAddr[0] = reinterpret_cast<const BYTE*>(GetProcAddress(exe, sym::RenderOneFrame));
    g_probeAddr[1] = reinterpret_cast<const BYTE*>(GetProcAddress(exe, sym::InitFromCamera));
    if (!g_probeAddr[0] || !g_probeAddr[1]
        || !ReadSelf(g_probeAddr[0], g_probeSnap[0]) || !ReadSelf(g_probeAddr[1], g_probeSnap[1])) {
        Log("Konnte Spielcode nicht lesen, VR inaktiv.");
        return false;
    }
    Log("Steam-Huelle erkannt: KTVR wartet, bis das Spiel gestartet ist, und setzt dann seine Hooks.");
    HANDLE t = CreateThread(nullptr, 0, DeferredInstallThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
    return t != nullptr;
}

} // namespace engine
} // namespace ktvr
