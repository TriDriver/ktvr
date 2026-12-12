// KTVR - gemeinsame Hilfen: Log und Konfiguration
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#include <cstdarg>
#include <string>

namespace ktvr {

struct Config {
    float worldScale = 1.0f;        // Spiel-Einheiten pro Meter
    bool  positionalTracking = true; // Kopfbewegung (Position) uebernehmen
    bool  syncedAfr = true;          // beide Augen aus demselben Spielzustand (Zeitfaktor-Trick)
    float syncedAfrRightFactor = 0.001f; // Zeitfaktor im Rechts-Frame (nicht 0: sonst haelt das Spiel es fuer Pause)
    bool  flipOffsetSign = false;    // falls das Bild seitlich "schielt": auf 1 setzen
    bool  mirrorLeftOnly = true;     // Desktop-Fenster nur mit linkem Auge aktualisieren
    int   recenterKey = VK_F8;
    int   toggleKey = VK_F9;
    bool  verboseLog = false;
    int   startMode = 0;             // 0 = Automatisch, 1 = immer VR, 2 = immer Leinwand
    float screenDistance = 2.0f;     // Abstand der Leinwand in Metern
    float screenWidth = 2.2f;        // Breite der Leinwand in Metern
    bool  recenterOnFirstDrive = true; // beim ersten Losfahren automatisch zentrieren
};

extern Config g_cfg;
extern wchar_t g_modDir[MAX_PATH];

void LoadConfig();
void Log(const char* fmt, ...);
#define VLOG(...) do { if (::ktvr::g_cfg.verboseLog) ::ktvr::Log(__VA_ARGS__); } while (0)

} // namespace ktvr
