#define CHUD_HOST_TEST 1

#include "../src/carplay_hud_app.cpp"

#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

struct MockSinkState {
    bool bools[600];
    unsigned textIds[600];
    char dataHud[128];
    char dataRgd[128];
    unsigned boolCalls;
    unsigned textIdCalls;
    unsigned dataCalls;
    MockSinkState() {
        memset(bools, 0, sizeof(bools));
        memset(textIds, 0, sizeof(textIds));
        dataHud[0] = '\0';
        dataRgd[0] = '\0';
        boolCalls = 0;
        textIdCalls = 0;
        dataCalls = 0;
    }
};

static void mockSetBool(void* ctx, unsigned id, bool v) {
    MockSinkState* s = static_cast<MockSinkState*>(ctx);
    assert(id < 600);
    s->bools[id] = v;
    s->boolCalls++;
}
static void mockSetTextId(void* ctx, unsigned id, unsigned tid) {
    MockSinkState* s = static_cast<MockSinkState*>(ctx);
    assert(id < 600);
    s->textIds[id] = tid;
    s->textIdCalls++;
}
static void mockSetData(void* ctx, unsigned id, const char* txt) {
    MockSinkState* s = static_cast<MockSinkState*>(ctx);
    if (id == chud::kModelDataHud) snprintf(s->dataHud, sizeof(s->dataHud), "%s", txt ? txt : "");
    else if (id == chud::kModelDataRgd) snprintf(s->dataRgd, sizeof(s->dataRgd), "%s", txt ? txt : "");
    s->dataCalls++;
}

struct MockBridgeServer {
    int listenFd;
    volatile int stop;
    HudConfig cfg;
    int previewSec;
    int resetCount;
    bool oemActive;
    bool oemSeen;
    uint32_t oemRx;
};

static void* mockBridgeThread(void* arg) {
    MockBridgeServer* srv = static_cast<MockBridgeServer*>(arg);
    while (!srv->stop) {
        struct pollfd pfd;
        pfd.fd = srv->listenFd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        if (poll(&pfd, 1, 20) <= 0) continue;
        int cfd = accept(srv->listenFd, NULL, NULL);
        if (cfd < 0) continue;
        char req[512];
        ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
        if (n > 0) {
            req[n] = '\0';
            if (strncmp(req, "SET ", 4) == 0) {
                hud_config_parse_text(&srv->cfg, req + 4);
            } else if (strncmp(req, "PREVIEW_STOP", 12) == 0) {
                srv->previewSec = 0;
            } else if (strncmp(req, "PREVIEW", 7) == 0) {
                srv->previewSec = 5;
            } else if (strncmp(req, "RESET_HUD", 9) == 0) {
                srv->resetCount++;
            }
            char resp[768];
            snprintf(resp, sizeof(resp),
                     "OK ver=0.15.0 enabled=%u hud_open=1 dev=0x0101 "
                     "oem_active=%d oem_seen=%d oem_rx=%u rs=1 man_cnt=4 "
                     "rx5201=12 rx5202=6 rx5204=3 err_streak=0 preview=%d "
                     "c01_ok=1 c01=0x001f show_lanes=%u show_street=%u show_distance=%u "
                     "oem_yield=%u force_ascii=%u layout_mode=%u primary_color=%u "
                     "dim_color=%u arc_poly_compat=%u\n",
                     static_cast<unsigned>(srv->cfg.enabled),
                     srv->oemActive ? 1 : 0,
                     srv->oemSeen ? 1 : 0,
                     static_cast<unsigned>(srv->oemRx),
                     srv->previewSec,
                     static_cast<unsigned>(srv->cfg.show_lanes),
                     static_cast<unsigned>(srv->cfg.show_street),
                     static_cast<unsigned>(srv->cfg.show_distance),
                     static_cast<unsigned>(srv->cfg.oem_yield),
                     static_cast<unsigned>(srv->cfg.force_ascii),
                     static_cast<unsigned>(srv->cfg.layout_mode),
                     static_cast<unsigned>(srv->cfg.primary_color),
                     static_cast<unsigned>(srv->cfg.dim_color),
                     static_cast<unsigned>(srv->cfg.arc_poly_compat));
            (void)send(cfd, resp, strlen(resp), 0);
        }
        close(cfd);
    }
    return NULL;
}

int main() {
    char tmpTmpl[] = "/tmp/chud_host_test_XXXXXX";
    char* tmpDir = mkdtemp(tmpTmpl);
    assert(tmpDir != NULL);

    char sockPath[128];
    snprintf(sockPath, sizeof(sockPath), "%s/hud_ctl.sock", tmpDir);

    // 1. Crash guard allows 3 starts, blocks 4th, clears cleanly
    assert(chud::crashGuardAllows(tmpDir) == true);
    assert(chud::crashGuardAllows(tmpDir) == true);
    assert(chud::crashGuardAllows(tmpDir) == true);
    assert(chud::crashGuardAllows(tmpDir) == false);
    chud::crashGuardClear(tmpDir);
    assert(chud::crashGuardAllows(tmpDir) == true);

    // 2. Offline mode: controller works without blocking when bridge socket is absent
    chud::Controller ctl;
    ctl.resetPaths(tmpDir, sockPath);
    ctl.loadFromDisk();
    MockSinkState sinkSt;
    chud::ModelSink sink = { &sinkSt, &mockSetBool, &mockSetTextId, &mockSetData };
    ctl.syncStatus(false);
    ctl.pushModels(sink);
    assert(ctl.status.online == false);
    assert(sinkSt.textIds[chud::kModelMainStatus] == chud::kTidMainOffline);
    assert(sinkSt.bools[chud::kModelEnabled] == true);
    assert(sinkSt.bools[chud::kModelLayComposite] == true);
    assert(sinkSt.bools[chud::kModelLaySplit] == false);

    // 3. Start real Unix socket mock bridge server
    MockBridgeServer srv;
    memset(&srv, 0, sizeof(srv));
    hud_config_set_defaults(&srv.cfg);
    srv.oemSeen = true;
    srv.oemRx = 7;

    unlink(sockPath);
    srv.listenFd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(srv.listenFd >= 0);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sockPath);
    assert(bind(srv.listenFd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0);
    assert(listen(srv.listenFd, 4) == 0);

    pthread_t th;
    assert(pthread_create(&th, NULL, &mockBridgeThread, &srv) == 0);

    // 4. Online sync + actions + persistence round-trip
    ctl.syncStatus(false);
    ctl.pushModels(sink);
    assert(ctl.status.online == true);
    assert(sinkSt.textIds[chud::kModelMainStatus] == chud::kTidMainOnline);
    assert(sinkSt.textIds[chud::kModelStBridge] == chud::kTidStOnlineOpen);
    assert(sinkSt.textIds[chud::kModelStYield] == chud::kTidStYieldArmed);
    assert(strstr(sinkSt.dataHud, "v0.15.0 dev=0x0101 OPEN c01=0x001f") != NULL);
    assert(strstr(sinkSt.dataRgd, "rs=1 man=4 rx=12/6/3 oem=7") != NULL);

    // Cycle primary color preset: 4 -> 6
    assert(ctl.handleAction(chud::kActCyclePriPreset, sink) == true);
    assert(ctl.cfg.primary_color == 6);
    assert(srv.cfg.primary_color == 6);
    assert(sinkSt.textIds[chud::kModelBtnPriPreset] == chud::kTidPriPresetBase + 6);
    assert(sinkSt.textIds[chud::kModelBtnPriStep] == chud::kTidPriStepBase + 6);

    // Step palette: 6 -> 7
    assert(ctl.handleAction(chud::kActStepPriPalette, sink) == true);
    assert(ctl.cfg.primary_color == 7);
    assert(srv.cfg.primary_color == 7);

    // Cycle dim color: 3 -> 2 -> 0 (hide)
    assert(ctl.handleAction(chud::kActCycleDimColor, sink) == true);
    assert(ctl.cfg.dim_color == 2);
    assert(ctl.handleAction(chud::kActCycleDimColor, sink) == true);
    assert(ctl.cfg.dim_color == 0);
    assert(sinkSt.textIds[chud::kModelBtnDimColor] == chud::kTidDimBase + 0);

    // Switch layout radio: split -> minimal
    assert(ctl.handleAction(chud::kActLayoutSplit, sink) == true);
    assert(ctl.cfg.layout_mode == HUD_LAYOUT_SPLIT);
    assert(sinkSt.bools[chud::kModelLaySplit] == true);
    assert(sinkSt.bools[chud::kModelLayComposite] == false);
    assert(ctl.handleAction(chud::kActLayoutMinimal, sink) == true);
    assert(ctl.cfg.layout_mode == HUD_LAYOUT_MINIMAL);
    assert(sinkSt.bools[chud::kModelLayMinimal] == true);
    assert(sinkSt.bools[chud::kModelLaySplit] == false);

    // Toggle street & master enabled
    assert(ctl.handleAction(chud::kActToggleStreet, sink) == true);
    assert(ctl.cfg.show_street == 0 && srv.cfg.show_street == 0);
    assert(ctl.handleAction(chud::kActToggleEnabled, sink) == true);
    assert(ctl.cfg.enabled == 0 && srv.cfg.enabled == 0);
    assert(sinkSt.textIds[chud::kModelMainStatus] == chud::kTidMainDisabled);

    // Save to disk and reload into a fresh Controller
    ctl.saveIfDirty();
    assert(ctl.cfgDirty == false);
    chud::Controller ctl2;
    ctl2.resetPaths(tmpDir, sockPath);
    ctl2.loadFromDisk();
    assert(ctl2.cfg.enabled == 0);
    assert(ctl2.cfg.show_street == 0);
    assert(ctl2.cfg.layout_mode == HUD_LAYOUT_MINIMAL);
    assert(ctl2.cfg.primary_color == 7);
    assert(ctl2.cfg.dim_color == 0);

    // Preview start/stop across distinct per-state raActions (202, 216, 226, 236) and HUD reset
    assert(ctl.handleAction(chud::kActPreview5s, sink) == true);
    assert(srv.previewSec == 5);
    assert(sinkSt.textIds[chud::kModelBtnPreview] == chud::kTidPreviewRunning);
    assert(ctl.handleAction(chud::kActPreviewColors, sink) == true);
    assert(srv.previewSec == 0);
    assert(sinkSt.textIds[chud::kModelBtnPreview] == chud::kTidPreviewIdle);
    assert(ctl.handleAction(chud::kActPreviewContent, sink) == true);
    assert(srv.previewSec == 5);
    assert(ctl.handleAction(chud::kActPreviewLayout, sink) == true);
    assert(srv.previewSec == 0);
    assert(ctl.handleAction(chud::kActResetHud, sink) == true);
    assert(srv.resetCount == 1);

    // Dirty-diff check: repeated pushModels with no changes emits ZERO Etch RPCs
    unsigned bBefore = sinkSt.boolCalls, tBefore = sinkSt.textIdCalls, dBefore = sinkSt.dataCalls;
    ctl.pushModels(sink);
    assert(sinkSt.boolCalls == bBefore && sinkSt.textIdCalls == tBefore && sinkSt.dataCalls == dBefore);

    // Re-clicking already-active radio layout forces re-asserting its bool model so HmiMain3D stays checked
    assert(ctl.cfg.layout_mode == HUD_LAYOUT_MINIMAL);
    bBefore = sinkSt.boolCalls;
    assert(ctl.handleAction(chud::kActLayoutMinimal, sink) == true);
    assert(sinkSt.boolCalls == bBefore + 1);
    assert(sinkSt.bools[chud::kModelLayMinimal] == true);

    // Simulate hud_bridge restart with reset defaults -> syncStatus detects drift and auto-repushes local cfg
    hud_config_set_defaults(&srv.cfg);
    assert(srv.cfg.primary_color == 4 && ctl.cfg.primary_color == 7);
    ctl.syncStatus(false);
    assert(srv.cfg.primary_color == 7);

    // Background idle timer returns 0 once saved & stable
    ctl.saveIfDirty();
    ctl.stableMarked = true;
    ctl.focusedState = 0;
    assert(ctl.nextTimerDelayMs() == 0);
    ctl.onStateFocus(chud::kStateStatus, true, sink);
    assert(ctl.nextTimerDelayMs() == 2000);
    ctl.onStateFocus(chud::kStateStatus, false, sink);
    assert(ctl.nextTimerDelayMs() == 0);

    // Reset defaults
    assert(ctl.handleAction(chud::kActResetDefaults, sink) == true);
    assert(ctl.cfg.enabled == 1 && ctl.cfg.primary_color == 4 && ctl.cfg.dim_color == 3);
    assert(ctl.cfg.layout_mode == HUD_LAYOUT_COMPOSITE && srv.cfg.primary_color == 4);

    srv.stop = 1;
    pthread_join(th, NULL);
    close(srv.listenFd);
    unlink(sockPath);

    printf("ALL test_hud_app_host ASSERTIONS PASSED!\n");
    return 0;
}
