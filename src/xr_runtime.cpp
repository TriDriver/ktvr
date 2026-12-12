// KTVR - OpenXR-Anbindung (D3D11)
//
// Ablauf (AFR = abwechselnd ein Auge pro Spiel-Frame):
//   Present(linkes Auge)  -> Backbuffer in Swapchain[0] kopieren
//   Present(rechtes Auge) -> Backbuffer in Swapchain[1] kopieren, xrEndFrame,
//                            dann sofort xrWaitFrame/xrBeginFrame/xrLocateViews fuer das naechste Paar.
// xrWaitFrame taktet damit das Spiel: ein Augenpaar pro Headset-Bild.
#define XR_USE_GRAPHICS_API_D3D11
#define XR_USE_PLATFORM_WIN32
#include "xr_runtime.h"
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <mutex>
#include <vector>
#include <cstring>
#include <atomic>

namespace ktvr {
namespace xr {

namespace {

struct EyeSwapchain {
    XrSwapchain handle = XR_NULL_HANDLE;
    std::vector<XrSwapchainImageD3D11KHR> images;
};

struct State {
    bool initTried = false;
    bool initOk = false;
    IDXGISwapChain* gameSwapchain = nullptr; // nur die erste Swapchain, die presentet
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;

    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSpace localSpace = XR_NULL_HANDLE;
    XrSpace viewSpace = XR_NULL_HANDLE;
    XrSessionState sessionState = XR_SESSION_STATE_UNKNOWN;
    bool sessionRunning = false;

    EyeSwapchain eye[2];
    UINT scWidth = 0, scHeight = 0;
    DXGI_FORMAT scFormat = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT bbFormat = DXGI_FORMAT_UNKNOWN;

    bool frameBegun = false;
    XrFrameState frameState{ XR_TYPE_FRAME_STATE };
    bool eyeFilled[2] = { false, false };
    XrCompositionLayerProjectionView layerViews[2]{};
    bool screenFilled = false;
    XrCompositionLayerQuad quad{ XR_TYPE_COMPOSITION_LAYER_QUAD };
};

State s;
std::atomic<bool> g_recenterEvent{ false };
std::mutex g_viewsMutex;
LatestViews g_views;

bool Check(XrResult r, const char* what) {
    if (XR_SUCCEEDED(r)) return true;
    char buf[XR_MAX_RESULT_STRING_SIZE] = "?";
    if (s.instance) xrResultToString(s.instance, r, buf);
    Log("OpenXR-Fehler bei %s: %s (%d)", what, buf, (int)r);
    return false;
}

// Passendes Swapchain-Format zum Backbuffer finden (CopyResource braucht dieselbe Formatfamilie).
DXGI_FORMAT PickFormat(DXGI_FORMAT bb) {
    uint32_t n = 0;
    xrEnumerateSwapchainFormats(s.session, 0, &n, nullptr);
    std::vector<int64_t> fmts(n);
    xrEnumerateSwapchainFormats(s.session, n, &n, fmts.data());

    DXGI_FORMAT candidates[3] = { DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN };
    // Der Backbuffer enthaelt bereits gamma-kodierte Werte -> sRGB-Variante bevorzugen,
    // damit der Compositor sie nicht ein zweites Mal kodiert.
    switch (bb) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        candidates[0] = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; candidates[1] = DXGI_FORMAT_R8G8B8A8_UNORM; break;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        candidates[0] = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; candidates[1] = DXGI_FORMAT_B8G8R8A8_UNORM; break;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        candidates[0] = DXGI_FORMAT_R10G10B10A2_UNORM; break;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        candidates[0] = DXGI_FORMAT_R16G16B16A16_FLOAT; break;
    default:
        candidates[0] = bb; break;
    }
    for (DXGI_FORMAT c : candidates) {
        if (c == DXGI_FORMAT_UNKNOWN) continue;
        for (int64_t f : fmts) if ((DXGI_FORMAT)f == c) return c;
    }
    Log("Kein passendes Swapchain-Format fuer Backbuffer-Format %d gefunden.", (int)bb);
    return DXGI_FORMAT_UNKNOWN;
}

void DestroySwapchains() {
    for (auto& e : s.eye) {
        if (e.handle) xrDestroySwapchain(e.handle);
        e.handle = XR_NULL_HANDLE;
        e.images.clear();
    }
    s.scWidth = s.scHeight = 0;
}

bool EnsureSwapchains(const D3D11_TEXTURE2D_DESC& bb) {
    if (s.eye[0].handle && s.scWidth == bb.Width && s.scHeight == bb.Height && s.bbFormat == bb.Format)
        return true;
    DestroySwapchains();
    DXGI_FORMAT fmt = PickFormat(bb.Format);
    if (fmt == DXGI_FORMAT_UNKNOWN) return false;
    if (bb.SampleDesc.Count != 1) { Log("Backbuffer mit MSAA wird nicht unterstuetzt."); return false; }

    for (int i = 0; i < 2; ++i) {
        XrSwapchainCreateInfo ci{ XR_TYPE_SWAPCHAIN_CREATE_INFO };
        ci.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        ci.format = (int64_t)fmt;
        ci.sampleCount = 1;
        ci.width = bb.Width;
        ci.height = bb.Height;
        ci.faceCount = 1;
        ci.arraySize = 1;
        ci.mipCount = 1;
        if (!Check(xrCreateSwapchain(s.session, &ci, &s.eye[i].handle), "xrCreateSwapchain")) { DestroySwapchains(); return false; }
        uint32_t n = 0;
        xrEnumerateSwapchainImages(s.eye[i].handle, 0, &n, nullptr);
        s.eye[i].images.assign(n, { XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR });
        if (!Check(xrEnumerateSwapchainImages(s.eye[i].handle, n, &n,
            reinterpret_cast<XrSwapchainImageBaseHeader*>(s.eye[i].images.data())), "xrEnumerateSwapchainImages")) {
            DestroySwapchains(); return false;
        }
    }
    s.scWidth = bb.Width; s.scHeight = bb.Height; s.scFormat = fmt; s.bbFormat = bb.Format;
    Log("Swapchains erstellt: %ux%u, Format %d (Backbuffer-Format %d)", bb.Width, bb.Height, (int)fmt, (int)bb.Format);
    return true;
}

bool Init(IDXGISwapChain* sc) {
    s.initTried = true;
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), (void**)&s.device)) || !s.device) {
        Log("Swapchain gehoert zu keinem D3D11-Geraet. Bitte im Spiel/Launcher DirectX 11 waehlen (DX12 wird nicht unterstuetzt).");
        return false;
    }
    s.device->GetImmediateContext(&s.context);

    const char* exts[] = { XR_KHR_D3D11_ENABLE_EXTENSION_NAME };
    XrInstanceCreateInfo ici{ XR_TYPE_INSTANCE_CREATE_INFO };
    strncpy(ici.applicationInfo.applicationName, "WRC9 KTVR", XR_MAX_APPLICATION_NAME_SIZE - 1);
    strncpy(ici.applicationInfo.engineName, "KT Engine", XR_MAX_ENGINE_NAME_SIZE - 1);
    ici.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0); // breit kompatibel
    ici.enabledExtensionCount = 1;
    ici.enabledExtensionNames = exts;
    if (!Check(xrCreateInstance(&ici, &s.instance), "xrCreateInstance")) {
        Log("Ist eine OpenXR-Laufzeit aktiv (SteamVR, Meta/Oculus, WMR, Pimax, Virtual Desktop)?");
        return false;
    }
    XrInstanceProperties ip{ XR_TYPE_INSTANCE_PROPERTIES };
    xrGetInstanceProperties(s.instance, &ip);
    Log("OpenXR-Laufzeit: %s", ip.runtimeName);

    XrSystemGetInfo sgi{ XR_TYPE_SYSTEM_GET_INFO };
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if (!Check(xrGetSystem(s.instance, &sgi, &s.systemId), "xrGetSystem")) return false;

    PFN_xrGetD3D11GraphicsRequirementsKHR getReq = nullptr;
    xrGetInstanceProcAddr(s.instance, "xrGetD3D11GraphicsRequirementsKHR", (PFN_xrVoidFunction*)&getReq);
    if (!getReq) { Log("xrGetD3D11GraphicsRequirementsKHR fehlt"); return false; }
    XrGraphicsRequirementsD3D11KHR req{ XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR };
    if (!Check(getReq(s.instance, s.systemId, &req), "xrGetD3D11GraphicsRequirementsKHR")) return false;

    // Adapter-Abgleich: Das Spiel muss auf der GPU laufen, an der das Headset haengt.
    IDXGIDevice* dxgiDev = nullptr;
    if (SUCCEEDED(s.device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev))) {
        IDXGIAdapter* ad = nullptr;
        if (SUCCEEDED(dxgiDev->GetAdapter(&ad))) {
            DXGI_ADAPTER_DESC d{}; ad->GetDesc(&d);
            if (memcmp(&d.AdapterLuid, &req.adapterLuid, sizeof(LUID)) != 0)
                Log("WARNUNG: Spiel-GPU und Headset-GPU unterscheiden sich. Session-Erstellung kann fehlschlagen.");
            ad->Release();
        }
        dxgiDev->Release();
    }

    XrGraphicsBindingD3D11KHR binding{ XR_TYPE_GRAPHICS_BINDING_D3D11_KHR };
    binding.device = s.device;
    XrSessionCreateInfo sci{ XR_TYPE_SESSION_CREATE_INFO };
    sci.next = &binding;
    sci.systemId = s.systemId;
    if (!Check(xrCreateSession(s.instance, &sci, &s.session), "xrCreateSession")) return false;

    XrReferenceSpaceCreateInfo rs{ XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
    rs.poseInReferenceSpace.orientation.w = 1.f;
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    if (!Check(xrCreateReferenceSpace(s.session, &rs, &s.localSpace), "LOCAL space")) return false;
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    if (!Check(xrCreateReferenceSpace(s.session, &rs, &s.viewSpace), "VIEW space")) return false;

    Log("OpenXR initialisiert, warte auf Session-Start.");
    return true;
}

void PollEvents() {
    XrEventDataBuffer ev{ XR_TYPE_EVENT_DATA_BUFFER };
    while (xrPollEvent(s.instance, &ev) == XR_SUCCESS) {
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            auto* sc = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
            s.sessionState = sc->state;
            Log("Session-Status: %d", (int)sc->state);
            if (sc->state == XR_SESSION_STATE_READY) {
                XrSessionBeginInfo bi{ XR_TYPE_SESSION_BEGIN_INFO };
                bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if (Check(xrBeginSession(s.session, &bi), "xrBeginSession")) s.sessionRunning = true;
            } else if (sc->state == XR_SESSION_STATE_STOPPING) {
                if (s.frameBegun) { // offenen Frame sauber schliessen
                    XrFrameEndInfo ei{ XR_TYPE_FRAME_END_INFO };
                    ei.displayTime = s.frameState.predictedDisplayTime;
                    ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
                    xrEndFrame(s.session, &ei);
                    s.frameBegun = false;
                }
                xrEndSession(s.session);
                s.sessionRunning = false;
                std::lock_guard<std::mutex> l(g_viewsMutex);
                g_views.valid = false;
            } else if (sc->state == XR_SESSION_STATE_EXITING || sc->state == XR_SESSION_STATE_LOSS_PENDING) {
                s.sessionRunning = false;
                std::lock_guard<std::mutex> l(g_viewsMutex);
                g_views.valid = false;
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            auto* rc = reinterpret_cast<XrEventDataReferenceSpaceChangePending*>(&ev);
            if (rc->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) {
                Log("Laufzeit hat neu zentriert (LOCAL-Raum geaendert).");
                g_recenterEvent = true;
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
            Log("OpenXR-Instanz geht verloren (Laufzeit beendet?).");
            s.sessionRunning = false;
            std::lock_guard<std::mutex> l(g_viewsMutex);
            g_views.valid = false;
        }
        ev = { XR_TYPE_EVENT_DATA_BUFFER };
    }
}

void BeginNextFrame() {
    if (s.frameBegun || !s.sessionRunning) return;
    XrFrameWaitInfo wi{ XR_TYPE_FRAME_WAIT_INFO };
    s.frameState = { XR_TYPE_FRAME_STATE };
    if (!Check(xrWaitFrame(s.session, &wi, &s.frameState), "xrWaitFrame")) return;
    XrFrameBeginInfo bi{ XR_TYPE_FRAME_BEGIN_INFO };
    XrResult br = xrBeginFrame(s.session, &bi);
    if (XR_FAILED(br)) { Check(br, "xrBeginFrame"); return; }
    s.frameBegun = true;
    s.eyeFilled[0] = s.eyeFilled[1] = false;
    s.screenFilled = false;

    XrViewLocateInfo li{ XR_TYPE_VIEW_LOCATE_INFO };
    li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    li.displayTime = s.frameState.predictedDisplayTime;
    li.space = s.localSpace;
    XrViewState vs{ XR_TYPE_VIEW_STATE };
    XrView views[2] = { { XR_TYPE_VIEW }, { XR_TYPE_VIEW } };
    uint32_t n = 0;
    if (!Check(xrLocateViews(s.session, &li, &vs, 2, &n, views), "xrLocateViews") || n != 2) return;
    bool poseOk = (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) != 0;

    XrSpaceLocation head{ XR_TYPE_SPACE_LOCATION };
    xrLocateSpace(s.viewSpace, s.localSpace, s.frameState.predictedDisplayTime, &head);

    std::lock_guard<std::mutex> l(g_viewsMutex);
    g_views.valid = poseOk;
    for (int e = 0; e < 2; ++e) {
        const XrPosef& p = views[e].pose;
        g_views.eyeQ[e][0] = p.orientation.x; g_views.eyeQ[e][1] = p.orientation.y;
        g_views.eyeQ[e][2] = p.orientation.z; g_views.eyeQ[e][3] = p.orientation.w;
        g_views.eyeP[e][0] = p.position.x; g_views.eyeP[e][1] = p.position.y; g_views.eyeP[e][2] = p.position.z;
        g_views.fov[e][0] = views[e].fov.angleLeft;  g_views.fov[e][1] = views[e].fov.angleRight;
        g_views.fov[e][2] = views[e].fov.angleUp;    g_views.fov[e][3] = views[e].fov.angleDown;
    }
    const XrPosef& hp = head.pose;
    g_views.headQ[0] = hp.orientation.x; g_views.headQ[1] = hp.orientation.y;
    g_views.headQ[2] = hp.orientation.z; g_views.headQ[3] = hp.orientation.w;
    g_views.headP[0] = hp.position.x; g_views.headP[1] = hp.position.y; g_views.headP[2] = hp.position.z;
}

void EndCurrentFrame() {
    if (!s.frameBegun) return;
    XrCompositionLayerProjection layer{ XR_TYPE_COMPOSITION_LAYER_PROJECTION };
    const XrCompositionLayerBaseHeader* layers[1] = { reinterpret_cast<XrCompositionLayerBaseHeader*>(&layer) };
    XrFrameEndInfo ei{ XR_TYPE_FRAME_END_INFO };
    ei.displayTime = s.frameState.predictedDisplayTime;
    ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    if (s.frameState.shouldRender && s.screenFilled) {
        layers[0] = reinterpret_cast<XrCompositionLayerBaseHeader*>(&s.quad);
        ei.layerCount = 1;
        ei.layers = layers;
    } else if (s.frameState.shouldRender && s.eyeFilled[0] && s.eyeFilled[1]) {
        layer.space = s.localSpace;
        layer.viewCount = 2;
        layer.views = s.layerViews;
        ei.layerCount = 1;
        ei.layers = layers;
    }
    Check(xrEndFrame(s.session, &ei), "xrEndFrame");
    s.frameBegun = false;
}

bool CopyToSwapchain(EyeSwapchain& sc, ID3D11Texture2D* backbuffer) {
    uint32_t idx = 0;
    XrSwapchainImageAcquireInfo ai{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
    if (!Check(xrAcquireSwapchainImage(sc.handle, &ai, &idx), "xrAcquireSwapchainImage")) return false;
    XrSwapchainImageWaitInfo wi{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
    wi.timeout = XR_INFINITE_DURATION;
    bool waited = Check(xrWaitSwapchainImage(sc.handle, &wi), "xrWaitSwapchainImage");
    if (waited) s.context->CopyResource(sc.images[idx].texture, backbuffer);
    XrSwapchainImageReleaseInfo ri{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
    Check(xrReleaseSwapchainImage(sc.handle, &ri), "xrReleaseSwapchainImage");
    return waited;
}

// Flaches Spielbild als Leinwand (Quad-Layer). Nutzt die Swapchain des linken Auges mit.
void CopyScreen(ID3D11Texture2D* backbuffer, const FrameRecord& rec) {
    if (!CopyToSwapchain(s.eye[0], backbuffer)) return;
    XrCompositionLayerQuad& q = s.quad;
    q = { XR_TYPE_COMPOSITION_LAYER_QUAD };
    q.layerFlags = 0; // deckend, Alpha des Spielbilds ignorieren
    q.space = s.localSpace;
    q.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    q.subImage.swapchain = s.eye[0].handle;
    q.subImage.imageRect.offset = { 0, 0 };
    q.subImage.imageRect.extent = { (int32_t)s.scWidth, (int32_t)s.scHeight };
    q.subImage.imageArrayIndex = 0;
    q.pose.orientation = { rec.screenQ[0], rec.screenQ[1], rec.screenQ[2], rec.screenQ[3] };
    q.pose.position = { rec.screenP[0], rec.screenP[1], rec.screenP[2] };
    float w = g_cfg.screenWidth;
    q.size = { w, w * (float)s.scHeight / (float)(s.scWidth ? s.scWidth : 1) };
    s.screenFilled = true;
    s.eyeFilled[0] = s.eyeFilled[1] = false; // halbes Augenpaar verwerfen
}

void CopyEye(int eye, ID3D11Texture2D* backbuffer, const FrameRecord& rec) {
    auto& sc = s.eye[eye];
    if (!CopyToSwapchain(sc, backbuffer)) return;
    s.screenFilled = false;

    XrCompositionLayerProjectionView& v = s.layerViews[eye];
    v = { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW };
    v.pose.orientation = { rec.poseQ[0], rec.poseQ[1], rec.poseQ[2], rec.poseQ[3] };
    v.pose.position = { rec.poseP[0], rec.poseP[1], rec.poseP[2] };
    v.fov = { rec.fov[0], rec.fov[1], rec.fov[2], rec.fov[3] };
    v.subImage.swapchain = sc.handle;
    v.subImage.imageRect.offset = { 0, 0 };
    v.subImage.imageRect.extent = { (int32_t)s.scWidth, (int32_t)s.scHeight };
    v.subImage.imageArrayIndex = 0;
    s.eyeFilled[eye] = true;
}

} // namespace

bool OnPresent(IDXGISwapChain* swapchain, const FrameRecord* rec) {
    if (!s.initTried) {
        s.gameSwapchain = swapchain;
        s.initOk = Init(swapchain);
        if (!s.initOk) Log("VR bleibt deaktiviert. Das Spiel laeuft normal weiter.");
    }
    if (!s.initOk || swapchain != s.gameSwapchain) return false;

    PollEvents();
    if (!s.sessionRunning) return false;

    // Erstes Paar starten, damit das Spiel ueberhaupt Posen bekommt.
    if (!s.frameBegun) BeginNextFrame();
    if (!s.frameBegun) return false;
    if (rec && rec->screen) {
        // Leinwand: jedes Spielbild ist ein eigener Headset-Frame
        ID3D11Texture2D* bb = nullptr;
        if (SUCCEEDED(swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb)) && bb) {
            D3D11_TEXTURE2D_DESC desc{}; bb->GetDesc(&desc);
            if (EnsureSwapchains(desc) && s.frameState.shouldRender) CopyScreen(bb, *rec);
            bb->Release();
        }
        EndCurrentFrame();
        BeginNextFrame();
        return false;
    }
    if (!rec || !rec->stereo) {
        // Mono-Frame (VR-Kamera per F9 aus, oder noch keine Pose): Headset-Frame leer
        // abschliessen, damit die Laufzeit nicht haengt, und den naechsten beginnen.
        EndCurrentFrame();
        BeginNextFrame();
        return false;
    }

    ID3D11Texture2D* bb = nullptr;
    if (FAILED(swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb)) || !bb) return false;
    D3D11_TEXTURE2D_DESC desc{}; bb->GetDesc(&desc);
    bool ok = EnsureSwapchains(desc);
    if (ok && s.frameState.shouldRender) CopyEye(rec->eye, bb, *rec);
    bb->Release();

    if (rec->eye == 1) {
        EndCurrentFrame();
        BeginNextFrame(); // blockiert bis zum naechsten Headset-Takt und liefert neue Posen
    }
    return g_cfg.mirrorLeftOnly && rec->eye == 1;
}

LatestViews GetLatestViews() {
    std::lock_guard<std::mutex> l(g_viewsMutex);
    return g_views;
}

bool IsSessionRunning() { return s.sessionRunning; }

bool ConsumeRecenterEvent() { return g_recenterEvent.exchange(false); }

void Shutdown() {
    DestroySwapchains();
    if (s.viewSpace) xrDestroySpace(s.viewSpace);
    if (s.localSpace) xrDestroySpace(s.localSpace);
    if (s.session) xrDestroySession(s.session);
    if (s.instance) xrDestroyInstance(s.instance);
    s.viewSpace = s.localSpace = XR_NULL_HANDLE;
    s.session = XR_NULL_HANDLE;
    s.instance = XR_NULL_HANDLE;
    if (s.context) { s.context->Release(); s.context = nullptr; }
    if (s.device) { s.device->Release(); s.device = nullptr; }
}

} // namespace xr
} // namespace ktvr
