# KTVR – VR-Mod für WRC 9 und V-Rally 4 (OpenXR)

Ein UEVR-artiger Injector für **WRC 9** (KT Engine). Er setzt die Spielkamera auf Kopf-Tracking um und gibt die Bilder über OpenXR an das Headset weiter. Das funktioniert mit SteamVR, Meta/Oculus, WMR, Pimax und Virtual Desktop.

> **Status: Version 0.3.2.** 0.1 lief beim ersten Test unter Linux/Proton im Rennen. Automatik, Leinwand und Zentrieren per Headset-Taste sind neu und noch ungetestet.
>
> Hinweis zur Entstehung: Der Code entstand per statischer Analyse von `WRC9.exe` (Build vom 05.03.2021), ohne Spiel und ohne Headset. Erwarte, dass beim ersten Start noch etwas angepasst werden muss. Das Log `ktvr.log` zeigt, an welcher Stelle es hakt.

---

## So funktioniert es

| Baustein | Umsetzung |
|---|---|
| Laden | Als `dinput8.dll`-Proxy im Spielordner. WRC9.exe importiert daraus nur `DirectInput8Create`, und das wird an die echte System-DLL weitergereicht. |
| Engine-Zugriff | Die EXE **exportiert ihre Engine-Funktionen mit vollen C++-Namen** (rund 25.000 Exporte). KTVR holt sie per `GetProcAddress`, also ohne Byte-Signaturen und ohne feste Adressen. |
| Kamera | Hook auf `ViewContext::InitFromCamera`, nur bei Aufrufen aus `Renderer::DoUpdate` (Hauptansicht). Die View-Matrix wird mit der Augen-Pose multipliziert, die Projektion bekommt das asymmetrische Frustum des Headsets. |
| Cockpit & Culling | Hook auf `ViewContext::SetProjection`. `RenderLoop::RestoreAfterCulling` und der Cockpit-„Front Pass“ bauen sonst eigene Projektionen (der Front Pass mit eigenem FOV). Sie werden erkannt, weil sie die Augen-View-Matrix tragen, und ebenfalls umgestellt. Tiefen-Terme und der Spiel-Offset (TAA-Jitter) bleiben erhalten. |
| Stereo | **AFR**: abwechselnd linkes und rechtes Auge pro Spiel-Frame, wie der AFR-Modus von UEVR. |
| Gleicher Spielzustand für beide Augen | `SyncedAFR`: Über die engine-eigene Funktion `GameContext::PushTimeFactor` läuft die Welt im linken Frame doppelt so schnell und steht im rechten still. Spieltempo gesamt: normal. |
| Ausgabe | Hook auf `IDXGISwapChain::Present`/`Present1`: Backbuffer → OpenXR-Swapchain des jeweiligen Auges; `xrWaitFrame` taktet das Spiel. |

### Was in der EXE gefunden wurde (zur Einordnung)

- Die Engine enthält eine **tote Oculus-Klasse** (`PlayAll::Game::Oculus`) samt LibOVR-Loader. Sie wird nirgends erzeugt, ein Einschalten per Schalter ist also nicht möglich.
- `ViewContext` hat Stereo-Vorbereitungen (`InitFromCameraStereo`, Matrizen pro Auge), die ebenfalls ungenutzt sind.
- Die Ansel-Schnittstelle (Fotomodus) kann zwar Pose, FOV und Projektions-Offset setzen. Sie schaltet aber auf eine Freikamera um und ist deshalb zum Fahren ungeeignet.

---

## Bauen (Windows)

Voraussetzungen: **Visual Studio 2022** (Workload „Desktopentwicklung mit C++“), **CMake ≥ 3.20**, **Git**. MinHook und das OpenXR-SDK lädt CMake selbst herunter.

```bat
cd ktvr
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Ergebnis: `build\Release\dinput8.dll` und `build\Release\ktvr.ini`.

## Bauen unter Linux (Cross-Compile mit MinGW-w64)

```bash
# Debian/Ubuntu
sudo apt install mingw-w64 cmake git
# Arch: sudo pacman -S mingw-w64-gcc cmake git
# Fedora: sudo dnf install mingw64-gcc-c++ cmake git

cd ktvr
cmake -B build-mingw -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-mingw -j
```

Ergebnis: `build-mingw/dinput8.dll` (Laufzeit statisch gelinkt, keine weiteren DLLs nötig).

Falls der OpenXR-Loader mit MinGW nicht durchbaut, ist die Alternative clang-cl mit den MSVC-Headern über [xwin](https://github.com/Jake-Shadle/xwin) (`cargo install xwin`, dann CMake mit `clang-cl`/`lld-link` als Compiler und den xwin-Pfaden).

### Spielen unter Proton

- Startoptionen in Steam: `WINEDLLOVERRIDES="dinput8=n,b" %command%`. Ohne das nimmt Wine sein eigenes dinput8 und lädt den Mod nicht.
- Für **SteamVR (Linux)** reicht das. Für **Monado/WiVRn** zusätzlich die Laufzeit und ihren Socket freigeben, z.B.:
  `XR_RUNTIME_JSON=/usr/share/openxr/1/openxr_monado.json PRESSURE_VESSEL_FILESYSTEMS_RW=$XDG_RUNTIME_DIR/monado_comp_ipc WINEDLLOVERRIDES="dinput8=n,b" %command%`
  (Pfade an deine Installation anpassen; bei WiVRn `openxr_wivrn.json` und `$XDG_RUNTIME_DIR/wivrn/comp_ipc`.)
- `ktvr.log` liegt im Spielordner (Steam-Bibliothek, nicht im Prefix).

## Installieren

1. `dinput8.dll` und `ktvr.ini` in den Ordner kopieren, in dem `WRC9.exe` liegt.
2. Im Spiel bzw. Launcher **DirectX 11** wählen. DX12 wird nicht unterstützt; das Log meldet es dann.
3. Im Spiel **V-Sync aus** und **Bildratenbegrenzung aus**. Den Takt gibt das Headset vor.
4. Kantenglättung möglichst auf **FXAA/aus** statt TAA (siehe unten).
5. **Cockpit- oder Motorhaubenkamera** wählen.
6. OpenXR-Laufzeit starten (z.B. SteamVR oder Meta-Link), dann das Spiel.

Entfernen: `dinput8.dll` löschen.

## Unterstützte Spiele

| Spiel | Status |
|---|---|
| WRC 9 Steam und Epic (Build 05.03.2021) | läuft (Steam-Version getestet unter Linux/Proton) |
| V-Rally 4 (Build 15.02.2019) | **experimentell, ab 0.3**. Alle Engine-Namen sind vorhanden, nur `Renderer::DoUpdate` hat eine andere Signatur, und die wird abgefangen. |

**Steam-Hülle (SteamStub):** Steam-Versionen können eine Hülle haben, mit oder ohne Verschlüsselung des Codes. WRC 9 (Steam) hat eine Hülle, aber lesbaren Code. Dort setzt KTVR seine Hooks sofort. V-Rally 4 (Steam) hat verschlüsselten Code, den das Spiel beim Start selbst entschlüsselt. KTVR verändert daran nichts. Es erkennt die Verschlüsselung an der Entropie des Codes, wartet, bis das Spiel läuft, und setzt erst dann seine Hooks. Im Log steht dann `Steam-Huelle erkannt` und kurz danach `Spiel gestartet …`.

Weil der Code nur zur Laufzeit lesbar ist, konnte das Matrix-Layout vorab nicht geprüft werden. Deshalb schreibt KTVR beim ersten Frame eine Zeile `Diagnose:` ins Log. Steht dort „passt“, ist die Grundlage dieselbe wie bei WRC 9.

## Modi (neu in 0.2)

| Modus | Verhalten |
|---|---|
| **Automatisch** (Standard) | VR-Kamera, solange du aus Cockpit- oder Fahrerkamera fährst. Menüs, Intros, Ladebildschirme, Pause, Wiederholungen und Außenkameras erscheinen als **Leinwand** vor dir im Raum. |
| Immer VR | Kopf-Kamera überall, wie in 0.1 |
| Immer Leinwand | Spiel nur als flache Leinwand |

Erkennung „fährt gerade“: Der Cockpit-Pass der Engine (`RenderLoop::SetupZFrontViewContext`) ist aktiv, und der Zeitfaktor ist nicht 0. Die Pause des Spiels (`KTUGuiManager::PauseGame`) setzt ihn auf 0.

## Tasten

| Taste | Funktion |
|---|---|
| F8 | Neu zentrieren (Blick geradeaus, im Sitz) |
| F9 | Modus wechseln: Automatisch → Immer VR → Immer Leinwand |
| Headset-Taste (z.B. Meta-Taste halten) | Neu zentrieren, sofern die Laufzeit das an Spiele meldet |

Beim ersten Losfahren zentriert KTVR automatisch (`RecenterOnFirstDrive=1`). Also einfach normal hinsetzen und nach vorn schauen, wenn die erste Prüfung startet.

---

## Bekannte Einschränkungen

- **Bildrate:** Bei AFR braucht jedes Headset-Bild zwei Spiel-Frames. 90 Hz am Headset bedeuten also 180 FPS im Spiel. Headset auf 72/80 Hz stellen oder Auflösung senken, sonst greift Reprojektion.
- **HUD und Menüs** sind ins Bild gezeichnet und kleben vor dem Gesicht (gleich in beiden Augen). Im Zweifel das HUD im Spiel ausblenden.
- **TAA, Bewegungsunschärfe, Augenadaption** vergleichen Bilder aufeinanderfolgender Frames. Bei AFR sind das abwechselnd verschiedene Augen, was zu Geisterbildern führt. Daher nach Möglichkeit abschalten.
- **Auflösung:** Jedes Auge bekommt die Spielauflösung. Die Seitenverhältnisse müssen nicht passen, weil der Compositor auf das Headset-FOV skaliert. Höher ist schärfer.
- **Online:** WRC 9 hat einen eigenen `AntiCheatManager` mit Code-Prüfsumme. KTVR verändert Code (drei Funktions-Hooks). **Nur offline nutzen**, keine Clubs und keine Ranglisten.
- **Nur DX11**, nur die Steam/Epic-Version mit diesem Build (die Exporte müssen passen; das Log meldet fehlende Symbole).

## Fehlersuche (`ktvr.log` im Spielordner)

| Symptom | Ursache / Lösung |
|---|---|
| Kein `ktvr.log` | DLL wurde nicht geladen: falscher Ordner, oder Visual-C++-Laufzeit fehlt. |
| „Symbol nicht gefunden“ | Andere Spielversion. Melde den Namen im Log. |
| „xrCreateInstance … Fehler“ | Keine aktive OpenXR-Laufzeit. In SteamVR bzw. der Meta-App als OpenXR-Standard setzen. |
| „gehört zu keinem D3D11-Gerät“ | Spiel läuft in DX12, auf DX11 umstellen. |
| Bild im Headset schielt, Ferne doppelt | `FlipOffsetSign=1` |
| Welt zu groß oder zu klein | `WorldScale` anpassen |
| Rennzeiten unrealistisch schnell, Replays im Zeitraffer | `SyncedAFRRightFactor` darf nicht 0 sein (Standard 0.001). Bei 0 zählt das Spiel jeden zweiten Frame als Pause. |
| Spiel friert ein oder läuft in Zeitlupe | `SyncedAFR=0` |
| Cockpit „schwimmt“ gegen die Landschaft | Der Front Pass wurde nicht umgestellt. Bitte mit `VerboseLog=1` melden. |
| Headset schwarz, Spiel läuft | Spiel-GPU ≠ Headset-GPU (Log-Warnung), oder Session nicht gestartet (Status-Zeilen im Log). |

## Nächste Ausbaustufen

1. **Echtes Stereo statt AFR:** Die Szene pro Spiel-Tick zweimal rendern, über `Renderer::DoUpdate` und den Render-Teil von `GameContext::RenderOneFrame`. Das halbiert die nötige Bildrate.
2. **HUD als eigene Ebene:** HUD-Pass (`HudRenderer::Render`) in ein eigenes Render-Target umleiten und als Quad-Layer anzeigen.
3. **DX12-Unterstützung** über `XR_KHR_D3D12_enable`.

## Projektstruktur

```
src/dllmain.cpp     dinput8-Proxy, Start
src/engine.cpp      Engine-Hooks (Kamera, Projektion, Frame, Present)
src/xr_runtime.cpp  OpenXR-Session, Swapchains, Frame-Takt
src/vrmath.h        Matrizen/Quaternionen in Engine-Konvention
src/common.cpp      Log und ktvr.ini
```
