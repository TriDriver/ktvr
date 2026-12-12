// KTVR - Hooks in die KT Engine (WRC9.exe)
#pragma once

namespace ktvr {
namespace engine {

// Loest alle Engine-Funktionen ueber die Export-Tabelle der EXE auf und setzt die Hooks.
// Wird aus DllMain aufgerufen (vor dem Spielstart).
bool Install();

} // namespace engine
} // namespace ktvr
