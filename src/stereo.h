// KTVR - Zustand eines gerenderten Spiel-Frames und Uebergabe an den Present-Hook
#pragma once
#include "vrmath.h"
#include <cstdint>

namespace ktvr {

// Was fuer einen Spiel-Frame galt, wird bis zum zugehoerigen Present mitgefuehrt,
// damit OpenXR genau die Pose bekommt, mit der dieses Bild gerendert wurde.
struct FrameRecord {
    bool     stereo = false;   // wurde dieser Frame als VR-Auge gerendert?
    bool     screen = false;   // flaches Bild als Leinwand im Raum zeigen (Menues, Intros, Pause)
    float    screenQ[4] = { 0, 0, 0, 1 }; // Pose der Leinwand im LOCAL-Raum
    float    screenP[3] = { 0, 0, -2 };
    int      eye = 0;          // 0 = links, 1 = rechts
    uint64_t serial = 0;       // fortlaufende Nummer (Debug)
    // Rohe OpenXR-Daten fuer die Abgabe an die Laufzeit
    float poseQ[4] = { 0, 0, 0, 1 };
    float poseP[3] = { 0, 0, 0 };
    float fov[4] = { 0, 0, 0, 0 }; // left, right, up, down (Radiant)
    // Fuer das Rendern im Spiel
    vrm::Mat4 invEye{};        // inverse Augen-Transformation im Kameraraum (inkl. WorldScale)
    vrm::EyeProj proj{};       // P00, P11, P02, P12
};

// Vom Spiel-Thread gefuellt, vom Present-Hook abgeholt.
void PushCompletedFrame(const FrameRecord& r);
bool TakeFrameForPresent(FrameRecord& out);

} // namespace ktvr
