// libCarPlayHudApp.so - Native EntryNav2 RHMI Settings PluginApp for mini-entrynav2-carplay-hud.
//
// Runs inside HmiMain3D as a lightweight native settings menu (Scheme A: pure native MINI
// checkboxes, buttons, separators, and status labels) and controls the background `hud_bridge`
// daemon via non-blocking Unix socket (/tmp/hud_ctl.sock) + atomic config persistence
// (/var/local/data/CarPlayHudApp/hud.conf).
//
// Design invariants:
//   1. Zero MOST I/O inside HmiMain3D.
//   2. Zero background socket/RPC polling during normal driving (driven by state focus + user actions).
//   3. Model dirty-diff caching so unchanged widgets never emit redundant Etch updateModel() RPCs.
//   4. No synchronous updateModel() inside onInit() (matches car-verified EntryAad lifecycle).
#include <dlfcn.h>
#include <new>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bmw_framework.hpp"
#include "hud_app_ids.hpp"
#include "hud_config.h"
#include "hud_ctl_client.hpp"
#include "hud_storage.hpp"

#define CHUD_APP_VERSION "0.15.1 EntryNav2"

namespace chud {

struct ModelSink {
    void* ctx;
    void (*setBool)(void* ctx, unsigned modelId, bool value);
    void (*setTextId)(void* ctx, unsigned modelId, unsigned textId);
    void (*setData)(void* ctx, unsigned modelId, const char* text);
};

// Pure UI/controller logic separated from bmw::PluginApp so host unit tests exercise every path.
class Controller {
public:
    HudConfig    cfg;
    BridgeStatus status;
    bool         cfgDirty;
    bool         initialSynced;
    long         initAtSec;
    bool         stableMarked;
    unsigned     focusedState;   // 0 when app is in background; 10..14 when a page has focus
    char         dataDir[192];
    char         confPath[256];
    char         sockPath[128];

    // Last-pushed model cache (dirty-diff: avoids redundant Etch RPCs)
    bool         cacheValid;
    bool         cachedBool[600];
    unsigned     cachedTid[600];
    char         cachedHudLine[96];
    char         cachedRgdLine[96];
    unsigned     forceBoolModelId; // non-zero to force re-asserting a clicked radio checkbox

    Controller() {
        resetPaths(CHUD_DATA_DIR, HUD_CTL_SOCK_PATH);
        hud_config_set_defaults(&cfg);
        status.clear();
        cfgDirty = false;
        initialSynced = false;
        initAtSec = -1;
        stableMarked = false;
        focusedState = 0;
        invalidateCache();
    }

    void invalidateCache() {
        cacheValid = false;
        memset(cachedBool, 0, sizeof(cachedBool));
        memset(cachedTid, 0, sizeof(cachedTid));
        cachedHudLine[0] = '\0';
        cachedRgdLine[0] = '\0';
        forceBoolModelId = 0;
    }

    void resetPaths(const char* dir, const char* sock) {
        snprintf(dataDir, sizeof(dataDir), "%s", dir ? dir : CHUD_DATA_DIR);
        snprintf(confPath, sizeof(confPath), "%s/hud.conf", dataDir);
        snprintf(sockPath, sizeof(sockPath), "%s", sock ? sock : HUD_CTL_SOCK_PATH);
    }

    void loadFromDisk() {
        loadHudConfigFile(confPath, cfg);
        cfgDirty = false;
        initAtSec = monoSec();
        stableMarked = false;
        invalidateCache();
    }

    void saveIfDirty() {
        if (!cfgDirty) return;
        if (saveHudConfigFile(dataDir, confPath, cfg)) {
            cfgDirty = false;
        }
    }

    void markStableIfDue() {
        if (stableMarked || initAtSec < 0) return;
        if (monoSec() - initAtSec >= kStableAfterS) {
            crashGuardClear(dataDir);
            stableMarked = true;
            hlog(dataDir, "marked stable after %lds uptime", kStableAfterS);
        }
    }

    static bool configEquals(const HudConfig& a, const HudConfig& b) {
        return a.enabled == b.enabled &&
               a.show_lanes == b.show_lanes &&
               a.show_street == b.show_street &&
               a.show_distance == b.show_distance &&
               a.oem_yield == b.oem_yield &&
               a.force_ascii == b.force_ascii &&
               a.layout_mode == b.layout_mode &&
               a.primary_color == b.primary_color &&
               a.dim_color == b.dim_color &&
               a.arc_poly_compat == b.arc_poly_compat;
    }

    void syncStatus(bool pushLocalConfig) {
        if (pushLocalConfig) {
            if (ctlPushConfig(sockPath, cfg, status)) {
                initialSynced = true;
            } else {
                initialSynced = false;
            }
            return;
        }
        if (ctlQueryStatus(sockPath, status)) {
            // Re-push our saved hud.conf on first contact, after bridge restart, or on config drift.
            if (!initialSynced || !configEquals(status.cfg, cfg)) {
                if (ctlPushConfig(sockPath, cfg, status)) {
                    initialSynced = true;
                } else {
                    initialSynced = false;
                }
            }
        } else {
            initialSynced = false;
        }
    }

    // Returns desired next work-timer delay in ms, or 0 when idle in background.
    // (Crash-guard stability clear runs on its own dedicated one-shot 120s Runnable.)
    unsigned nextTimerDelayMs() const {
        if (cfgDirty) return 500;
        if (status.online && status.preview_sec > 0) return 1000;
        if (focusedState == kStateStatus) return 2000;
        return 0;
    }

    static unsigned nextPrimaryPreset(unsigned cur) {
        static const unsigned kPresets[] = { 4, 6, 2, 9, 11 };
        const size_t n = sizeof(kPresets) / sizeof(kPresets[0]);
        for (size_t i = 0; i < n; ++i) {
            if (kPresets[i] == cur) return kPresets[(i + 1) % n];
        }
        return kPresets[0];
    }

    static unsigned stepPrimaryPalette(unsigned cur) {
        if (cur < HUD_COLOR_MIN || cur >= HUD_COLOR_MAX) return HUD_COLOR_MIN;
        return cur + 1;
    }

    static unsigned nextDimColor(unsigned cur) {
        if (cur == 3) return 2;
        if (cur == 2) return 0;
        return 3;
    }

    void onStateFocus(unsigned stateId, bool focused, const ModelSink& sink) {
        if (focused) {
            focusedState = stateId;
            syncStatus(false);
            pushModels(sink);
        } else if (focusedState == stateId) {
            focusedState = 0;
        }
    }

    bool handleAction(unsigned actionId, const ModelSink& sink) {
        bool configChanged = false;
        forceBoolModelId = 0;
        switch (actionId) {
        case kActToggleEnabled:
            cfg.enabled = cfg.enabled ? 0 : 1;
            configChanged = true;
            break;
        case kActPreview5s:
        case kActPreviewContent:
        case kActPreviewColors:
        case kActPreviewLayout: {
            char resp[768];
            const char* cmd = (status.online && status.preview_sec > 0) ? "PREVIEW_STOP\n" : "PREVIEW 5\n";
            if (sendCtlCommand(sockPath, cmd, resp, sizeof(resp))) {
                parseStatusLine(resp, status);
            } else {
                status.clear();
                initialSynced = false;
            }
            pushModels(sink);
            return true;
        }
        case kActToggleLanes:
            cfg.show_lanes = cfg.show_lanes ? 0 : 1;
            configChanged = true;
            break;
        case kActToggleStreet:
            cfg.show_street = cfg.show_street ? 0 : 1;
            configChanged = true;
            break;
        case kActToggleDist:
            cfg.show_distance = cfg.show_distance ? 0 : 1;
            configChanged = true;
            break;
        case kActToggleYield:
            cfg.oem_yield = cfg.oem_yield ? 0 : 1;
            configChanged = true;
            break;
        case kActToggleAscii:
            cfg.force_ascii = cfg.force_ascii ? 0 : 1;
            configChanged = true;
            break;
        case kActCyclePriPreset:
            cfg.primary_color = static_cast<uint8_t>(nextPrimaryPreset(cfg.primary_color));
            configChanged = true;
            break;
        case kActStepPriPalette:
            cfg.primary_color = static_cast<uint8_t>(stepPrimaryPalette(cfg.primary_color));
            configChanged = true;
            break;
        case kActCycleDimColor:
            cfg.dim_color = static_cast<uint8_t>(nextDimColor(cfg.dim_color));
            configChanged = true;
            break;
        case kActToggleArcCompat:
            cfg.arc_poly_compat = cfg.arc_poly_compat ? 0 : 1;
            configChanged = true;
            break;
        case kActLayoutComposite:
            cfg.layout_mode = HUD_LAYOUT_COMPOSITE;
            forceBoolModelId = kModelLayComposite;
            configChanged = true;
            break;
        case kActLayoutSplit:
            cfg.layout_mode = HUD_LAYOUT_SPLIT;
            forceBoolModelId = kModelLaySplit;
            configChanged = true;
            break;
        case kActLayoutMinimal:
            cfg.layout_mode = HUD_LAYOUT_MINIMAL;
            forceBoolModelId = kModelLayMinimal;
            configChanged = true;
            break;
        case kActRefreshStatus:
            syncStatus(false);
            pushModels(sink);
            return true;
        case kActResetHud: {
            char resp[768];
            if (sendCtlCommand(sockPath, "RESET_HUD\n", resp, sizeof(resp))) {
                parseStatusLine(resp, status);
            } else {
                status.clear();
                initialSynced = false;
            }
            pushModels(sink);
            return true;
        }
        case kActResetDefaults:
            hud_config_set_defaults(&cfg);
            configChanged = true;
            break;
        default:
            return false;
        }

        if (configChanged) {
            hud_config_sanitize(&cfg);
            cfgDirty = true;
            syncStatus(true);
            pushModels(sink);
        }
        return true;
    }

    void emitBool(const ModelSink& sink, unsigned id, bool v) {
        if (!cacheValid || cachedBool[id] != v || forceBoolModelId == id) {
            cachedBool[id] = v;
            sink.setBool(sink.ctx, id, v);
        }
    }

    void emitTextId(const ModelSink& sink, unsigned id, unsigned tid) {
        if (!cacheValid || cachedTid[id] != tid) {
            cachedTid[id] = tid;
            sink.setTextId(sink.ctx, id, tid);
        }
    }

    void pushModels(const ModelSink& sink) {
        if (!sink.setBool || !sink.setTextId || !sink.setData) return;

        // Checkboxes (only emit changed values, plus forced radio re-assert)
        emitBool(sink, kModelEnabled,      cfg.enabled != 0);
        emitBool(sink, kModelShowLanes,    cfg.show_lanes != 0);
        emitBool(sink, kModelShowStreet,   cfg.show_street != 0);
        emitBool(sink, kModelShowDistance, cfg.show_distance != 0);
        emitBool(sink, kModelOemYield,     cfg.oem_yield != 0);
        emitBool(sink, kModelForceAscii,   cfg.force_ascii != 0);
        emitBool(sink, kModelArcCompat,    cfg.arc_poly_compat != 0);
        emitBool(sink, kModelLayComposite, cfg.layout_mode == HUD_LAYOUT_COMPOSITE);
        emitBool(sink, kModelLaySplit,     cfg.layout_mode == HUD_LAYOUT_SPLIT);
        emitBool(sink, kModelLayMinimal,   cfg.layout_mode == HUD_LAYOUT_MINIMAL);
        forceBoolModelId = 0;

        // Dynamic button / status TextIDs
        emitTextId(sink, kModelBtnPreview,
                   (status.online && status.preview_sec > 0) ? kTidPreviewRunning : kTidPreviewIdle);

        unsigned mainTid = kTidMainOffline;
        if (status.online) {
            if (!cfg.enabled) mainTid = kTidMainDisabled;
            else if (status.oem_active) mainTid = kTidMainYielding;
            else mainTid = kTidMainOnline;
        }
        emitTextId(sink, kModelMainStatus, mainTid);

        unsigned pri = cfg.primary_color;
        if (pri < HUD_COLOR_MIN || pri > HUD_COLOR_MAX) pri = 4;
        emitTextId(sink, kModelBtnPriPreset, kTidPriPresetBase + pri);
        emitTextId(sink, kModelBtnPriStep,   kTidPriStepBase + pri);

        unsigned dim = cfg.dim_color;
        if (dim != 0 && (dim < HUD_COLOR_MIN || dim > HUD_COLOR_MAX)) dim = 3;
        emitTextId(sink, kModelBtnDimColor, kTidDimBase + dim);

        // Status page localized rows
        unsigned stBridge = kTidStOffline;
        if (status.online) {
            stBridge = status.hud_open ? kTidStOnlineOpen : kTidStOnlineIdle;
        }
        emitTextId(sink, kModelStBridge, stBridge);

        unsigned stYield = kTidStYieldOff;
        if (cfg.oem_yield) {
            if (status.online && status.oem_active) stYield = kTidStYieldActive;
            else if (status.online && status.oem_seen) stYield = kTidStYieldArmed;
            else stYield = kTidStYieldStandby;
        }
        emitTextId(sink, kModelStYield, stYield);

        // Status page live telemetry ASCII rows (raDataModel)
        char hudLine[96];
        char rgdLine[96];
        if (status.online) {
            if (status.c01_ok) {
                snprintf(hudLine, sizeof(hudLine), "HUD: v%s dev=0x%04x %s c01=0x%04x err=%d",
                         status.ver[0] ? status.ver : "?",
                         static_cast<unsigned>(status.dev),
                         status.hud_open ? "OPEN" : "IDLE",
                         static_cast<unsigned>(status.c01),
                         status.err_streak);
            } else {
                snprintf(hudLine, sizeof(hudLine), "HUD: v%s dev=0x%04x %s c01=-- err=%d",
                         status.ver[0] ? status.ver : "?",
                         static_cast<unsigned>(status.dev),
                         status.hud_open ? "OPEN" : "IDLE",
                         status.err_streak);
            }
            snprintf(rgdLine, sizeof(rgdLine), "RGD: rs=%u man=%u rx=%u/%u/%u oem=%u",
                     static_cast<unsigned>(status.rs),
                     static_cast<unsigned>(status.man_cnt),
                     static_cast<unsigned>(status.rx5201),
                     static_cast<unsigned>(status.rx5202),
                     static_cast<unsigned>(status.rx5204),
                     static_cast<unsigned>(status.oem_rx));
        } else {
            snprintf(hudLine, sizeof(hudLine), "HUD: bridge offline (/tmp/hud_ctl.sock)");
            snprintf(rgdLine, sizeof(rgdLine), "RGD: --");
        }
        if (!cacheValid || strcmp(cachedHudLine, hudLine) != 0) {
            snprintf(cachedHudLine, sizeof(cachedHudLine), "%s", hudLine);
            sink.setData(sink.ctx, kModelDataHud, hudLine);
        }
        if (!cacheValid || strcmp(cachedRgdLine, rgdLine) != 0) {
            snprintf(cachedRgdLine, sizeof(cachedRgdLine), "%s", rgdLine);
            sink.setData(sink.ctx, kModelDataRgd, rgdLine);
        }
        cacheValid = true;
    }
};

#ifndef CHUD_HOST_TEST
namespace {

pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
bmw::PluginApp* g_app = NULL;
Controller      g_ctl;
bool            g_workArmed = false;

struct StandInRunnable { void** vptr; };
void runnableNoop(void*) {}

void initRunnable(StandInRunnable& r, void** vtbl, void (*run)(void*)) {
    void** base = reinterpret_cast<void**>(dlsym(RTLD_DEFAULT, "_ZTVN3bmw8RunnableE"));
    if (base) memcpy(vtbl, base, 5 * sizeof(void*));
    else { vtbl[0] = NULL; vtbl[1] = NULL; }
    vtbl[2] = reinterpret_cast<void*>(&runnableNoop);
    vtbl[3] = reinterpret_cast<void*>(&runnableNoop);
    vtbl[4] = reinterpret_cast<void*>(run);
    r.vptr = vtbl + 2;
}

StandInRunnable g_workRunnable;
void* g_workVtbl[5];
StandInRunnable g_stableRunnable;
void* g_stableVtbl[5];
void* g_vtbl[2 + kVtblSlots];

void sinkSetBool(void* ctx, unsigned modelId, bool v) {
    static_cast<bmw::PluginApp*>(ctx)->updateModel(modelId, v);
}
void sinkSetTextId(void* ctx, unsigned modelId, unsigned textId) {
    static_cast<bmw::PluginApp*>(ctx)->updateModel(modelId, bmw::TextID(textId));
}
void sinkSetData(void* ctx, unsigned modelId, const char* text) {
    static_cast<bmw::PluginApp*>(ctx)->updateModel(modelId, text ? text : "");
}

ModelSink makePluginSink(bmw::PluginApp* app) {
    ModelSink s;
    s.ctx = app;
    s.setBool = &sinkSetBool;
    s.setTextId = &sinkSetTextId;
    s.setData = &sinkSetData;
    return s;
}

void armWorkLocked(bmw::PluginApp* app, unsigned delayMs) {
    if (!app || delayMs == 0 || g_workArmed) return;
    g_workArmed = true;
    app->post(reinterpret_cast<bmw::Runnable*>(&g_workRunnable), delayMs);
}

void stableRun(void*) {
    if (!g_app) return;
    pthread_mutex_lock(&g_mu);
    g_ctl.markStableIfDue();
    pthread_mutex_unlock(&g_mu);
}

void workRun(void*) {
    bmw::PluginApp* app = g_app;
    if (!app) return;
    pthread_mutex_lock(&g_mu);
    g_workArmed = false;
    g_ctl.saveIfDirty();
    if (!g_ctl.cacheValid || g_ctl.focusedState != 0 ||
        (g_ctl.status.online && g_ctl.status.preview_sec > 0)) {
        g_ctl.syncStatus(false);
        g_ctl.pushModels(makePluginSink(app));
    }
    unsigned nextDelayMs = g_ctl.nextTimerDelayMs();
    if (nextDelayMs > 0) {
        armWorkLocked(app, nextDelayMs);
    }
    pthread_mutex_unlock(&g_mu);
}

template <unsigned ActionId>
bool onAction(void* ctx, const bmw::Parcel&) {
    bmw::PluginApp* app = static_cast<bmw::PluginApp*>(ctx);
    if (!app) return false;
    pthread_mutex_lock(&g_mu);
    bool ok = g_ctl.handleAction(ActionId, makePluginSink(app));
    unsigned nextDelayMs = g_ctl.nextTimerDelayMs();
    if (nextDelayMs > 0) {
        armWorkLocked(app, nextDelayMs);
    }
    pthread_mutex_unlock(&g_mu);
    return ok;
}

template <unsigned StateId>
bool onStateFocus(void* ctx, const bmw::Parcel& parcel) {
    bmw::PluginApp* app = static_cast<bmw::PluginApp*>(ctx);
    if (!app) return false;
    bool focused = false;
    parcel.readBool(focused);
    pthread_mutex_lock(&g_mu);
    g_ctl.onStateFocus(StateId, focused, makePluginSink(app));
    unsigned nextDelayMs = g_ctl.nextTimerDelayMs();
    if (nextDelayMs > 0) {
        armWorkLocked(app, nextDelayMs);
    }
    pthread_mutex_unlock(&g_mu);
    return true;
}

typedef bool (*ActionStub)(void*, const bmw::Parcel&);
void regAction(bmw::PluginApp* app, unsigned actionId, ActionStub stub) {
    bmw::ActionDelegate d;
    d.object = app;
    d.stub = stub;
    app->addHandler(actionId, d);
}
void regStateFocus(bmw::PluginApp* app, unsigned stateId, ActionStub stub) {
    bmw::ActionDelegate d;
    d.object = app;
    d.stub = stub;
    app->addHandler(stateId, 1, d); // eventId=1: RHMI state focus (car-verified in EntryAad)
}

bool appOnInit(bmw::PluginApp* self) {
    g_app = self;
    // Register all action & state handlers before base onInit() (car-verified EntryAad order).
    regAction(self, kActToggleEnabled,   &onAction<kActToggleEnabled>);
    regAction(self, kActPreview5s,       &onAction<kActPreview5s>);
    regAction(self, kActToggleLanes,     &onAction<kActToggleLanes>);
    regAction(self, kActToggleStreet,    &onAction<kActToggleStreet>);
    regAction(self, kActToggleDist,      &onAction<kActToggleDist>);
    regAction(self, kActToggleYield,     &onAction<kActToggleYield>);
    regAction(self, kActToggleAscii,     &onAction<kActToggleAscii>);
    regAction(self, kActPreviewContent,  &onAction<kActPreviewContent>);
    regAction(self, kActCyclePriPreset,  &onAction<kActCyclePriPreset>);
    regAction(self, kActStepPriPalette,  &onAction<kActStepPriPalette>);
    regAction(self, kActCycleDimColor,   &onAction<kActCycleDimColor>);
    regAction(self, kActToggleArcCompat, &onAction<kActToggleArcCompat>);
    regAction(self, kActPreviewColors,   &onAction<kActPreviewColors>);
    regAction(self, kActLayoutComposite, &onAction<kActLayoutComposite>);
    regAction(self, kActLayoutSplit,     &onAction<kActLayoutSplit>);
    regAction(self, kActLayoutMinimal,   &onAction<kActLayoutMinimal>);
    regAction(self, kActPreviewLayout,   &onAction<kActPreviewLayout>);
    regAction(self, kActRefreshStatus,   &onAction<kActRefreshStatus>);
    regAction(self, kActResetHud,        &onAction<kActResetHud>);
    regAction(self, kActResetDefaults,   &onAction<kActResetDefaults>);

    regStateFocus(self, kStateMain,    &onStateFocus<kStateMain>);
    regStateFocus(self, kStateContent, &onStateFocus<kStateContent>);
    regStateFocus(self, kStateColors,  &onStateFocus<kStateColors>);
    regStateFocus(self, kStateLayout,  &onStateFocus<kStateLayout>);
    regStateFocus(self, kStateStatus,  &onStateFocus<kStateStatus>);

    bool ok = self->onInit();
    // Never call updateModel() synchronously inside onInit(); defer initial push via 1.5s Runnable.
    pthread_mutex_lock(&g_mu);
    g_ctl.loadFromDisk();
    g_workArmed = false;
    initRunnable(g_workRunnable, g_workVtbl, &workRun);
    initRunnable(g_stableRunnable, g_stableVtbl, &stableRun);
    armWorkLocked(self, 1500);
    self->post(reinterpret_cast<bmw::Runnable*>(&g_stableRunnable),
               static_cast<unsigned>(kStableAfterS * 1000L));
    pthread_mutex_unlock(&g_mu);

    hlog(CHUD_DATA_DIR, "onInit ok=%d v=%s", static_cast<int>(ok), CHUD_APP_VERSION);
    return ok;
}

void appOnError(bmw::PluginApp*, unsigned code, const bmw::BasicString<char>& text) {
    const char* s = text.raw();
    hlog(CHUD_DATA_DIR, "onError %u: %s", code, s ? s : "(null)");
}

void appOnFinalize(bmw::PluginApp* self) {
    hlog(CHUD_DATA_DIR, "onFinalize");
    g_app = NULL;
    pthread_mutex_lock(&g_mu);
    g_workArmed = false;
    g_ctl.saveIfDirty();
    pthread_mutex_unlock(&g_mu);
    self->onFinalize();
}

bmw::PluginApp* createApp(bmw::IDispatcher& dispatcher, const char* name,
                          const bmw::Bundle& params, const bmw::Bundle& config) {
    ensureDir(CHUD_DATA_DIR);
    hlog(CHUD_DATA_DIR, "create(name=%s) %s", name ? name : "(null)", CHUD_APP_VERSION);
    if (fileExists(CHUD_DATA_DIR "/app.disable") || fileExists(CHUD_PLUGIN_DIR "/app.disable")) {
        hlog(CHUD_DATA_DIR, "disabled by app.disable");
        return NULL;
    }
    if (g_app) {
        hlog(CHUD_DATA_DIR, "create: already created");
        return NULL;
    }
    if (!crashGuardAllows(CHUD_DATA_DIR)) return NULL;

    void* mem = ::operator new(bmw::kPluginAppStorage);
    memset(mem, 0, bmw::kPluginAppStorage);
    bmw::PluginApp* app = new (mem) bmw::PluginApp(
        dispatcher, bmw::BasicString<char>(name ? name : "CarPlayHudApp"),
        1, 0, bmw::RHMI_INTERFACE_VERSION_1, params, config);

    void** base = *reinterpret_cast<void***>(app);
    memcpy(g_vtbl, base - 2, sizeof(g_vtbl));
    g_vtbl[2 + kSlotOnInit]     = reinterpret_cast<void*>(&appOnInit);
    g_vtbl[2 + kSlotOnError]    = reinterpret_cast<void*>(&appOnError);
    g_vtbl[2 + kSlotOnFinalize] = reinterpret_cast<void*>(&appOnFinalize);
    *reinterpret_cast<void***>(app) = g_vtbl + 2;

    g_app = app;
    return app;
}

void destroyApp(void* app) {
    hlog(CHUD_DATA_DIR, "destroy(%p)", app);
    if (!app) return;
    if (app == g_app) g_app = NULL;
    void** vt = *reinterpret_cast<void***>(app);
    reinterpret_cast<void (*)(void*)>(vt[1])(app);
}

} // namespace
#endif // CHUD_HOST_TEST

} // namespace chud

#ifndef CHUD_HOST_TEST
extern "C" {
struct HudPluginAppInfo {
    uint16_t versionMajor;
    uint16_t versionMinor;
    const char* name;
    const char* vendor;
    uint32_t rhmiInterfaceVersion;
    bmw::PluginApp* (*create)(bmw::IDispatcher&, const char*, const bmw::Bundle&, const bmw::Bundle&);
    void (*destroy)(void*);
};
__attribute__((visibility("default"))) HudPluginAppInfo pluginAppInfo = {
    1, 0, "CARPLAY HUD", "MINI-HUD", 1, &chud::createApp, &chud::destroyApp
};
}
#endif
