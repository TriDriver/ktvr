#include "common.h"
#include <mutex>

namespace ktvr {

Config g_cfg;
wchar_t g_modDir[MAX_PATH] = L".";

static std::mutex g_logMutex;
static FILE* g_logFile = nullptr;

void Log(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (!g_logFile) {
        std::wstring path = std::wstring(g_modDir) + L"\\ktvr.log";
        g_logFile = _wfopen(path.c_str(), L"w");
        if (!g_logFile) return;
    }
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(g_logFile, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap; va_start(ap, fmt);
    vfprintf(g_logFile, fmt, ap);
    va_end(ap);
    fputc('\n', g_logFile);
    fflush(g_logFile);
}

static float ReadFloat(const wchar_t* path, const wchar_t* key, float def) {
    wchar_t buf[64];
    wchar_t defBuf[64]; swprintf(defBuf, 64, L"%g", (double)def);
    GetPrivateProfileStringW(L"VR", key, defBuf, buf, 64, path);
    return (float)wcstod(buf, nullptr);
}
static int ReadInt(const wchar_t* path, const wchar_t* key, int def) {
    wchar_t buf[64];
    wchar_t defBuf[64]; swprintf(defBuf, 64, L"%d", def);
    GetPrivateProfileStringW(L"VR", key, defBuf, buf, 64, path);
    return (int)wcstol(buf, nullptr, 0); // erlaubt auch 0x77
}

void LoadConfig() {
    std::wstring path = std::wstring(g_modDir) + L"\\ktvr.ini";
    Config c;
    c.worldScale           = ReadFloat(path.c_str(), L"WorldScale", c.worldScale);
    c.positionalTracking   = ReadInt(path.c_str(), L"PositionalTracking", 1) != 0;
    c.syncedAfr            = ReadInt(path.c_str(), L"SyncedAFR", 1) != 0;
    c.syncedAfrRightFactor = ReadFloat(path.c_str(), L"SyncedAFRRightFactor", c.syncedAfrRightFactor);
    c.flipOffsetSign       = ReadInt(path.c_str(), L"FlipOffsetSign", 0) != 0;
    c.mirrorLeftOnly       = ReadInt(path.c_str(), L"MirrorLeftOnly", 1) != 0;
    c.recenterKey          = ReadInt(path.c_str(), L"RecenterKey", VK_F8);
    c.toggleKey            = ReadInt(path.c_str(), L"ToggleKey", VK_F9);
    c.verboseLog           = ReadInt(path.c_str(), L"VerboseLog", 0) != 0;
    c.startMode            = ReadInt(path.c_str(), L"Mode", 0);
    c.screenDistance       = ReadFloat(path.c_str(), L"ScreenDistance", c.screenDistance);
    c.screenWidth          = ReadFloat(path.c_str(), L"ScreenWidth", c.screenWidth);
    c.recenterOnFirstDrive = ReadInt(path.c_str(), L"RecenterOnFirstDrive", 1) != 0;
    if (c.startMode < 0 || c.startMode > 2) c.startMode = 0;
    if (c.screenDistance < 0.3f) c.screenDistance = 0.3f;
    if (c.screenWidth < 0.2f) c.screenWidth = 0.2f;
    if (c.worldScale <= 0.f) c.worldScale = 1.f;
    // Untergrenze 0.001: Bei 0 haelt das Spiel jeden zweiten Frame fuer eine Pause,
    // dann laufen Stoppuhr und Replays nur halb so schnell.
    if (c.syncedAfrRightFactor < 0.001f) {
        if (c.syncedAfrRightFactor < 0.0009f)
            Log("SyncedAFRRightFactor=%.4f ist zu klein, verwende 0.001 (sonst falsche Rennzeiten).", c.syncedAfrRightFactor);
        c.syncedAfrRightFactor = 0.001f;
    }
    if (c.syncedAfrRightFactor > 1.f) c.syncedAfrRightFactor = 1.f;
    g_cfg = c;
    Log("Config: WorldScale=%.3f Positional=%d SyncedAFR=%d RightFactor=%.3f FlipOffset=%d MirrorLeftOnly=%d",
        c.worldScale, c.positionalTracking, c.syncedAfr, c.syncedAfrRightFactor, c.flipOffsetSign, c.mirrorLeftOnly);
    Log("Config: Mode=%d ScreenDistance=%.2f ScreenWidth=%.2f RecenterOnFirstDrive=%d",
        c.startMode, c.screenDistance, c.screenWidth, c.recenterOnFirstDrive);
}

} // namespace ktvr
