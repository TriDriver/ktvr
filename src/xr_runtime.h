// KTVR - OpenXR-Anbindung (D3D11)
#pragma once
#include "common.h"
#include "stereo.h"
#include <d3d11.h>
#include <dxgi.h>

namespace ktvr {

struct LatestViews {
    bool  valid = false;
    float eyeQ[2][4]{}, eyeP[2][3]{}, fov[2][4]{};
    float headQ[4]{ 0, 0, 0, 1 }, headP[3]{};
};

namespace xr {

// Wird aus dem Present-Hook aufgerufen (Render-Thread). Initialisiert OpenXR beim ersten Aufruf.
// Gibt true zurueck, wenn das Desktop-Present fuer diesen Frame uebersprungen werden soll.
bool OnPresent(IDXGISwapChain* swapchain, const FrameRecord* rec);

// Vom Spiel-Thread: zuletzt ermittelte Augen-Posen (thread-sicher kopiert).
LatestViews GetLatestViews();

bool IsSessionRunning();

// true, wenn die Laufzeit seit dem letzten Aufruf neu zentriert hat (z.B. Meta-/System-Taste)
bool ConsumeRecenterEvent();
void Shutdown();

} // namespace xr
} // namespace ktvr
