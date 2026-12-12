// KTVR - Einstieg als dinput8.dll-Proxy
// WRC9.exe importiert aus DINPUT8.dll nur DirectInput8Create. Diese DLL liegt neben der EXE,
// wird dadurch automatisch geladen, setzt die Hooks und reicht DirectInput an das echte
// System-dinput8.dll weiter (Lenkraeder etc. funktionieren normal).
#include "common.h"
#include "engine.h"
#include "xr_runtime.h"
#include <unknwn.h>

using Fn_DirectInput8Create = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
static Fn_DirectInput8Create g_realCreate = nullptr;
static HMODULE g_realDinput = nullptr;

static bool LoadRealDinput() {
    if (g_realCreate) return true;
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring path = std::wstring(sys) + L"\\dinput8.dll";
    g_realDinput = LoadLibraryW(path.c_str());
    if (!g_realDinput) return false;
    g_realCreate = reinterpret_cast<Fn_DirectInput8Create>(GetProcAddress(g_realDinput, "DirectInput8Create"));
    return g_realCreate != nullptr;
}

// Export ueber dinput8.def als "DirectInput8Create"
extern "C" HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE inst, DWORD ver, REFIID riid, LPVOID* out, LPUNKNOWN outer) {
    if (!LoadRealDinput()) return E_FAIL;
    return g_realCreate(inst, ver, riid, out, outer);
}

static bool IsKtEngineGame() {
    // Pruefen anhand eines Engine-Exports statt des Dateinamens
    return GetProcAddress(GetModuleHandleW(nullptr), "?RenderOneFrame@GameContext@Game@PlayAll@@QEAAHXZ") != nullptr;
}

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(mod);
        GetModuleFileNameW(mod, ktvr::g_modDir, MAX_PATH);
        if (wchar_t* slash = wcsrchr(ktvr::g_modDir, L'\\')) *slash = 0;
        ktvr::LoadConfig();
        ktvr::Log("KTVR 0.3.2 geladen.");
        wchar_t exe[MAX_PATH] = L"?";
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const wchar_t* exeName = wcsrchr(exe, L'\\') ? wcsrchr(exe, L'\\') + 1 : exe;
        ktvr::Log("Spiel: %ls", exeName);
        if (!IsKtEngineGame()) {
            ktvr::Log("Kein KT-Engine-Spiel erkannt, Mod bleibt inaktiv (nur DirectInput-Weiterleitung).");
            return TRUE;
        }
        ktvr::engine::Install();
    }
    return TRUE;
}
