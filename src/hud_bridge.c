/*
 * hud_bridge.c - CarPlay iAP2 RGD -> EntryNav2 MOST HUDTerminal (0x82/0x00) live bridge
 *
 * Receives iAP2 0x5201 / 0x5202 / 0x5203 / 0x5204 packets over /tmp/carplay_rgd.sock
 * from carplay-shim.so and renders maneuver icon (1.GuidingIcon 120x72), lane guidance
 * (1.LaneGuidance 184x17), distance, unit, and road name on MOST FBlock 0x82/0x00.
 */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "hud_config.h"
#include "hud_oem_obs.h"
#include "hud_render.h"
#include "iap2_rgd.h"
#include "vmost_api.h"

#define HUD_BRIDGE_VERSION             "0.15.5"
#define HUD_LOG_RING_CAP               (64 * 1024)
#define HUD_LOG_MAX_CLIENTS            4
#define HUD_OEM_ACK_COALESCE_MS         60ULL   /* coalesce burst acks after OEM clear */
#define HUD_OEM_CHILD_TOUCH_COALESCE_MS 350ULL  /* wait for apnl6 draw->TopFrame vis=1 after 0x0210/0x0220/0x020E */
#define HUD_OEM_EXT_CREATE_COALESCE_MS 150ULL  /* brief settle after EXTERNAL CREATE ack */
#define HUD_OEM_ACK_TIMEOUT_MS         1500ULL /* fallback restore if HW ack is ever lost */
#define HUD_OEM_CHILD_WRITE_WINDOW_MS  2000ULL /* recent apnl6 0x0210/0x0220 write window */
#define HUD_INFLIGHT_STALE_MS          4000ULL /* auto-expire stale self in-flight counters */
#define HUD_FLUSH_INFLIGHT_STALE_MS     250ULL /* MHP 0x0300 flush ACK arrives in ~5-20ms on MOST */
#define HUD_SHIM_SELF_FLUSH_GUARD_MS     80ULL /* guard window after our own flush before accepting shim 0x0300 */

#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC 0
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

/* Creation handles */
enum {
    H_FRAME = 1,
    H_DIST  = 2,
    H_UNIT  = 3,
    H_STREET = 4,
    H_ICON1 = 5,
    H_ICON2 = 6,
    H_LANE1 = 7,
    H_LANE2 = 8,
    H_MAX   = 16
};

static volatile sig_atomic_t g_running = 1;
static volatile sig_atomic_t g_term_sig = 0;
static const char * volatile g_stage = "init";
static int g_force_ascii = 0;
static int g_mhp_flush_logs = 0;
static HudConfig g_cfg = { 1, 1, 1, 1, 1, 0, HUD_LAYOUT_COMPOSITE, 4, 3, 0 };
static int g_cfg_cli_ascii = 0;
static const char *g_config_path = HUD_CONFIG_PATH_DEFAULT;
static int g_ctl_listen_fd = -1;
static int g_vmost_fd = -1;
static uint64_t g_preview_until_ms = 0;
static int g_preview_was_active = 0;
static int g_ctl_reset_req = 0;
static volatile uint16_t g_hud_c01_mask = 0;
static volatile int g_hud_c01_valid = 0;
static uint8_t  g_stat_rs = 0;
static uint16_t g_stat_man_cnt = 0;
static uint32_t g_stat_rx5201 = 0;
static uint32_t g_stat_rx5202 = 0;
static uint32_t g_stat_rx5204 = 0;
static char     g_stat_source[32] = "";

static char   g_log_ring[HUD_LOG_RING_CAP];
static size_t g_log_ring_head = 0;
static size_t g_log_ring_len = 0;
static int    g_log_stream_listen_fd = -1;
static int    g_log_ingest_fd = -1;
static int    g_log_clients[HUD_LOG_MAX_CLIENTS] = { -1, -1, -1, -1 };
static int    g_log_evict_next = 0;

static uint16_t g_created_inst[H_MAX];
static volatile int g_created_seen[H_MAX];
static volatile int g_mhp_ready = 0;
static volatile uint16_t g_discovered_hud_dev = 0;
static volatile uint16_t g_queried_w = 0;
static volatile uint16_t g_queried_h = 0;
static volatile uint16_t g_queried_inst = 0;
static volatile uint64_t g_factory_busy_until_ms = 0;
static volatile int g_hud_opening = 0;
static volatile int g_hud_error_seen = 0;
static volatile int g_hud_err_streak = 0;

static uint16_t g_icon_w = 120;
static uint16_t g_icon_h = 72;
static uint16_t g_lane_w = 184;
static uint16_t g_lane_h = 17;

typedef struct {
    int      open;
    int      shadows_reg;
    uint16_t dev;
    uint16_t frame_id;
    uint16_t dist_id;
    uint16_t unit_id;
    uint16_t street_id;
    uint16_t icon1_id;
    uint16_t icon2_id;
    uint16_t lane1_id;
    uint16_t lane2_id;
    uint16_t icon_front;
    uint16_t lane_front;
    uint8_t  icon_was_visible;
    uint8_t  lane_was_visible;
    int      need_full_restore;
    int      oem_wait_ack;
    uint8_t  oem_wait_long_coalesce;
    uint8_t  oem_wait_sw_zero_off;
    uint8_t  frame_hidden_for_oem;
    uint16_t oem_last_icon_id;
    uint16_t oem_wait_func;
    uint16_t oem_wait_inst;
    uint64_t oem_wait_deadline_ms;
    uint64_t restore_at_ms;
    uint8_t  inflight_flush;
    uint64_t inflight_flush_ts;
    uint8_t  inflight_vis[H_MAX];
    uint8_t  inflight_text[H_MAX];
    uint8_t  inflight_rm[H_MAX];
    uint8_t  inflight_sw[H_MAX];
    uint64_t inflight_vis_ts[H_MAX];
    uint64_t inflight_text_ts[H_MAX];
    uint64_t inflight_rm_ts[H_MAX];
    uint64_t inflight_sw_ts[H_MAX];
    uint64_t oem_child_write_ms[H_MAX];
    uint8_t  carplay_dirty[H_MAX];
    uint8_t  oem_hid_by_yield[H_MAX];
    uint32_t last_hash;
    uint32_t last_icon_hash;
    uint32_t last_lane_hash;
    char     last_dist[32];
    char     last_unit[16];
    char     last_street[HUD_STR_MAX];
} HudSession;

static HudSession g_hud;

/* Persistent OEM HUD occupancy state (lives outside HudSession so cleanup never drops a hold). */
#define HUD_OEM_MAX_ACTIVE 16
typedef struct {
    uint16_t active_insts[HUD_OEM_MAX_ACTIVE];
    int      active_count;
    int      ever_seen;
    int      obs_fd;
    uint32_t rx_events;
} HudOemState;

static HudOemState g_oem = { { 0 }, 0, 0, -1, 0 };

static int hud_oem_is_active(void) {
    return g_cfg.oem_yield && g_oem.active_count > 0;
}

static int hud_oem_find_active(uint16_t inst) {
    for (int i = 0; i < g_oem.active_count; i++) {
        if (g_oem.active_insts[i] == inst) return i;
    }
    return -1;
}

static void hud_oem_add_active(uint16_t inst) {
    if (inst == 0 || hud_oem_find_active(inst) >= 0) return;
    if (g_oem.active_count < HUD_OEM_MAX_ACTIVE) {
        g_oem.active_insts[g_oem.active_count++] = inst;
    }
}

static void hud_oem_remove_active(uint16_t inst) {
    int idx = hud_oem_find_active(inst);
    if (idx < 0) return;
    for (int i = idx + 1; i < g_oem.active_count; i++) {
        g_oem.active_insts[i - 1] = g_oem.active_insts[i];
    }
    g_oem.active_count--;
}

#ifdef HUD_BRIDGE_HOST_TEST
static uint64_t g_test_now_ms = 0;
static uint64_t now_ms(void) {
    return g_test_now_ms;
}
#else
static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}
#endif

static void hud_wait_oem_ack_ex(uint64_t tnow, uint16_t func_id, uint16_t inst_id, uint8_t long_coalesce) {
    if (!g_hud.open || inst_id == 0) return;
    g_hud.need_full_restore = 1;
    g_hud.oem_wait_ack = 1;
    g_hud.oem_wait_long_coalesce = long_coalesce ? 1u : 0u;
    g_hud.oem_wait_sw_zero_off = 0u;
    g_hud.oem_wait_func = func_id;
    g_hud.oem_wait_inst = inst_id;
    g_hud.oem_wait_deadline_ms = tnow + HUD_OEM_ACK_TIMEOUT_MS;
    g_hud.restore_at_ms = 0;
}

/* EntryNav2 apnnavc sends OpType=0x08 (StartResult, pkt_mode=2, wait_ack=0) for these
 * functions; F56 optical HUD (dev=0x0101) replies with MHP 0x0300 ResultAck when apnl6
 * flushes its packetizer rather than a per-function 0x0D ResultAck. */
static int hud_is_packetized_noack_func(uint16_t func_id) {
    return func_id == HUD_FUNC_SET_VISIBILITY ||
           func_id == HUD_FUNC_SWITCH_VISIBILITY ||
           func_id == HUD_FUNC_IMAGE_ADD_BITMAP ||
           func_id == HUD_FUNC_IMAGE_ADD_POLYGON ||
           func_id == HUD_FUNC_IMAGE_ADD_CIRCLE ||
           func_id == HUD_FUNC_IMAGE_ADD_CIRCLE_DIA ||
           func_id == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS;
}

static uint64_t hud_ack_coalesce_delay(uint16_t func_id, uint8_t long_coalesce) {
    if (long_coalesce || func_id == HUD_FUNC_TEXTAREA_SET_TEXT ||
        func_id == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS) {
        return HUD_OEM_CHILD_TOUCH_COALESCE_MS;
    }
    return HUD_OEM_ACK_COALESCE_MS;
}

static void hud_schedule_coalesced_restore(uint64_t tnow, uint64_t delay_ms) {
    if (!g_hud.open) return;
    g_hud.need_full_restore = 1;
    uint64_t target = tnow + delay_ms;
    if (g_hud.restore_at_ms == 0 || target > g_hud.restore_at_ms) {
        g_hud.restore_at_ms = target;
    }
}

static void log_ring_append(const char *data, size_t len) {
    if (!data || len == 0) return;
    if (len >= HUD_LOG_RING_CAP) {
        memcpy(g_log_ring, data + (len - HUD_LOG_RING_CAP), HUD_LOG_RING_CAP);
        g_log_ring_head = 0;
        g_log_ring_len = HUD_LOG_RING_CAP;
        return;
    }
    size_t first = HUD_LOG_RING_CAP - g_log_ring_head;
    if (first >= len) {
        memcpy(g_log_ring + g_log_ring_head, data, len);
        g_log_ring_head = (g_log_ring_head + len) % HUD_LOG_RING_CAP;
    } else {
        memcpy(g_log_ring + g_log_ring_head, data, first);
        memcpy(g_log_ring, data + first, len - first);
        g_log_ring_head = len - first;
    }
    if (g_log_ring_len + len <= HUD_LOG_RING_CAP) g_log_ring_len += len;
    else g_log_ring_len = HUD_LOG_RING_CAP;
}

static void log_client_send_best_effort(int fd, const char *data, size_t len, int idx) {
    if (fd < 0 || !data || len == 0) return;
    ssize_t rc = send(fd, data, len, MSG_NOSIGNAL | MSG_DONTWAIT);
    if (rc < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        close(fd);
        g_log_clients[idx] = -1;
    }
}

static void log_stream_emit_raw(const char *line, size_t len) {
    if (!line || len == 0) return;
    log_ring_append(line, len);
    for (int i = 0; i < HUD_LOG_MAX_CLIENTS; i++) {
        if (g_log_clients[i] >= 0) {
            log_client_send_best_effort(g_log_clients[i], line, len, i);
        }
    }
}

static void log_stream_emit(const char *tag, const char *msg) {
    char buf[768];
    int n = snprintf(buf, sizeof(buf), "%s %s\n", tag, msg ? msg : "");
    if (n <= 0) return;
    size_t len = (size_t)n;
    if (len >= sizeof(buf)) {
        len = sizeof(buf) - 1;
        buf[len - 1] = '\n';
    }
    log_stream_emit_raw(buf, len);
}

static void set_fd_cloexec_nonblock(int fd, int nonblock) {
    if (fd < 0) return;
    int fd_flags = fcntl(fd, F_GETFD, 0);
    if (fd_flags >= 0) (void)fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC);
    if (nonblock) {
        int fl = fcntl(fd, F_GETFL, 0);
        if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    }
}

static void log_stream_accept_clients(void) {
    if (g_log_stream_listen_fd < 0) return;
    for (;;) {
        int cfd = accept(g_log_stream_listen_fd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        set_fd_cloexec_nonblock(cfd, 1);
        int slot = -1;
        for (int i = 0; i < HUD_LOG_MAX_CLIENTS; i++) {
            if (g_log_clients[i] < 0) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            slot = g_log_evict_next % HUD_LOG_MAX_CLIENTS;
            g_log_evict_next = (slot + 1) % HUD_LOG_MAX_CLIENTS;
            close(g_log_clients[slot]);
            g_log_clients[slot] = -1;
        }
        g_log_clients[slot] = cfd;
        /* Replay in-memory ring buffer snapshot to newly attached phone client */
        if (g_log_ring_len > 0) {
            size_t start = (g_log_ring_head + HUD_LOG_RING_CAP - g_log_ring_len) % HUD_LOG_RING_CAP;
            if (start + g_log_ring_len <= HUD_LOG_RING_CAP) {
                log_client_send_best_effort(cfd, g_log_ring + start, g_log_ring_len, slot);
            } else {
                size_t first = HUD_LOG_RING_CAP - start;
                log_client_send_best_effort(cfd, g_log_ring + start, first, slot);
                if (g_log_clients[slot] >= 0) {
                    log_client_send_best_effort(cfd, g_log_ring, g_log_ring_len - first, slot);
                }
            }
        }
    }
}

static void log_ingest_drain(void) {
    if (g_log_ingest_fd < 0) return;
    char buf[600];
    for (int i = 0; i < 64; i++) {
        ssize_t n = recv(g_log_ingest_fd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
        if (n <= 0) break;
        buf[n] = '\0';
        while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
        if (n > 0) log_stream_emit("[SHIM]", buf);
    }
}

static void event_log(const char *fmt, ...) {
    uint64_t ms = now_ms();
    char body[512];
    int head = snprintf(body, sizeof(body), "[%llu.%03llu] ",
                        (unsigned long long)(ms / 1000ULL), (unsigned long long)(ms % 1000ULL));
    if (head < 0) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(body + head, sizeof(body) - (size_t)head, fmt, ap);
    va_end(ap);
    if (n < 0) return;

    log_stream_emit("[EVENT]", body);
}

static void bridge_log(const char *fmt, ...) {
    uint64_t ms = now_ms();
    char body[512];
    int head = snprintf(body, sizeof(body), "[%llu.%03llu] ",
                        (unsigned long long)(ms / 1000ULL), (unsigned long long)(ms % 1000ULL));
    if (head < 0) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(body + head, sizeof(body) - (size_t)head, fmt, ap);
    va_end(ap);
    if (n < 0) return;

    log_stream_emit("[BRIDGE]", body);
}

static void on_term_sig(int sig) {
    g_term_sig = sig;
    g_running = 0;
}

static void write_str_fd(int fd, const char *s) {
    if (!s) return;
    size_t n = 0;
    while (s[n]) n++;
    if (n > 0) {
        ssize_t ignored = write(fd, s, n);
        (void)ignored;
    }
}

static void on_crash_sig(int sig) {
    char sigbuf[16];
    int pos = 0;
    int v = sig;
    if (v < 0) { sigbuf[pos++] = '-'; v = -v; }
    char tmp[12];
    int tn = 0;
    do { tmp[tn++] = (char)('0' + (v % 10)); v /= 10; } while (v > 0 && tn < 12);
    while (tn > 0 && pos < (int)sizeof(sigbuf) - 1) sigbuf[pos++] = tmp[--tn];
    sigbuf[pos] = '\0';
    write_str_fd(STDERR_FILENO, "\n[hud_bridge CRASH] sig=");
    write_str_fd(STDERR_FILENO, sigbuf);
    write_str_fd(STDERR_FILENO, " stage=");
    write_str_fd(STDERR_FILENO, g_stage ? g_stage : "?");
    write_str_fd(STDERR_FILENO, "\n");
    _exit(128 + sig);
}

static void put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFF);
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xFF);
    p[1] = (uint8_t)((v >> 16) & 0xFF);
    p[2] = (uint8_t)((v >> 8) & 0xFF);
    p[3] = (uint8_t)(v & 0xFF);
}

static uint16_t get_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static int is_our_handle(uint16_t h) {
    return h >= H_FRAME && h <= H_LANE2;
}

static int our_inst_slot(uint16_t inst_id) {
    if (inst_id == 0) return 0;
    if (inst_id == g_hud.frame_id)  return H_FRAME;
    if (inst_id == g_hud.dist_id)   return H_DIST;
    if (inst_id == g_hud.unit_id)   return H_UNIT;
    if (inst_id == g_hud.street_id) return H_STREET;
    if (inst_id == g_hud.icon1_id)  return H_ICON1;
    if (inst_id == g_hud.icon2_id)  return H_ICON2;
    if (inst_id == g_hud.lane1_id)  return H_LANE1;
    if (inst_id == g_hud.lane2_id)  return H_LANE2;
    return 0;
}

static int is_our_inst(uint16_t inst_id) {
    return our_inst_slot(inst_id) != 0;
}

static void hud_mark_carplay_dirty(uint16_t inst_id) {
    int slot = our_inst_slot(inst_id);
    if (slot > 0 && slot < H_MAX) {
        g_hud.carplay_dirty[slot] = 1;
        g_hud.oem_child_write_ms[slot] = 0;
        g_hud.oem_hid_by_yield[slot] = 0;
    }
}

static void hud_expire_slot_pair(uint8_t *ctr, uint64_t *ts, uint64_t tnow) {
    if (*ctr > 0 && *ts != 0 && tnow > *ts && (tnow - *ts) > HUD_INFLIGHT_STALE_MS) {
        *ctr = 0;
        *ts = 0;
    }
}

static void hud_expire_stale_inflight(uint64_t tnow) {
    if (g_hud.inflight_flush > 0 && g_hud.inflight_flush_ts != 0 &&
        tnow > g_hud.inflight_flush_ts &&
        (tnow - g_hud.inflight_flush_ts) > HUD_FLUSH_INFLIGHT_STALE_MS) {
        g_hud.inflight_flush = 0;
        g_hud.inflight_flush_ts = 0;
    }
    for (int i = 0; i < H_MAX; i++) {
        hud_expire_slot_pair(&g_hud.inflight_vis[i],  &g_hud.inflight_vis_ts[i],  tnow);
        hud_expire_slot_pair(&g_hud.inflight_text[i], &g_hud.inflight_text_ts[i], tnow);
        hud_expire_slot_pair(&g_hud.inflight_rm[i],   &g_hud.inflight_rm_ts[i],   tnow);
        hud_expire_slot_pair(&g_hud.inflight_sw[i],   &g_hud.inflight_sw_ts[i],   tnow);
    }
}

static void hud_note_our_tx(uint16_t func_id, uint16_t inst_id) {
    if (!g_hud.open || g_hud_opening) return;
    int slot = (func_id == HUD_FUNC_SWITCH_VISIBILITY && inst_id == 0) ? 0 : our_inst_slot(inst_id);
    if ((inst_id != 0 && slot <= 0) || slot < 0 || slot >= H_MAX) return;
    if (inst_id == 0 && func_id != HUD_FUNC_SWITCH_VISIBILITY) return;
    uint64_t tnow = now_ms();
    hud_expire_stale_inflight(tnow);
    uint8_t *ctr = NULL;
    uint64_t *ts = NULL;
    if (func_id == HUD_FUNC_SET_VISIBILITY) { ctr = &g_hud.inflight_vis[slot]; ts = &g_hud.inflight_vis_ts[slot]; }
    else if (func_id == HUD_FUNC_TEXTAREA_SET_TEXT) { ctr = &g_hud.inflight_text[slot]; ts = &g_hud.inflight_text_ts[slot]; }
    else if (func_id == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS) { ctr = &g_hud.inflight_rm[slot]; ts = &g_hud.inflight_rm_ts[slot]; }
    else if (func_id == HUD_FUNC_SWITCH_VISIBILITY) { ctr = &g_hud.inflight_sw[slot]; ts = &g_hud.inflight_sw_ts[slot]; }
    if (ctr && ts) {
        if (*ctr < 255) (*ctr)++;
        *ts = tnow;
    }
}

static void hud_complete_oem_wait_ack(uint64_t tnow, uint16_t rx_func, uint32_t op_type, uint16_t rx_inst, const char *src) {
    uint64_t delay_ms = hud_ack_coalesce_delay(g_hud.oem_wait_func, g_hud.oem_wait_long_coalesce);
    bridge_log("[HUD_OEM_ACK] %s rx func=0x%04x op=0x%02x inst=0x%04x -> restore in %llums",
               src, (unsigned)rx_func, (unsigned)op_type, (unsigned)rx_inst,
               (unsigned long long)delay_ms);
    event_log("[HUD_OEM_ACK] %s rx func=0x%04x op=0x%02x inst=0x%04x -> restore in %llums",
              src, (unsigned)rx_func, (unsigned)op_type, (unsigned)rx_inst,
              (unsigned long long)delay_ms);
    g_hud.oem_wait_ack = 0;
    g_hud.oem_wait_long_coalesce = 0;
    g_hud.oem_wait_sw_zero_off = 0;
    g_hud.oem_wait_deadline_ms = 0;
    hud_schedule_coalesced_restore(tnow, delay_ms);
}

/* Returns: 1 if consumed as our own in-flight ack, 2 if matched pending OEM ack, 0 otherwise. */
static int hud_on_hw_ack(uint16_t func_id, uint32_t op_type, uint16_t inst_id) {
    if (!g_hud.open) return 0;
    if (inst_id == 0 && func_id != HUD_FUNC_SWITCH_VISIBILITY) return 0;
    uint64_t tnow = now_ms();
    hud_expire_stale_inflight(tnow);
    if (inst_id == 0 && func_id == HUD_FUNC_SWITCH_VISIBILITY) {
        if (g_hud.inflight_sw[0] > 0) {
            g_hud.inflight_sw[0]--;
            if (g_hud.inflight_sw[0] == 0) g_hud.inflight_sw_ts[0] = 0;
            return 1;
        }
    } else {
        int slot = our_inst_slot(inst_id);
        if (slot > 0 && slot < H_MAX) {
            uint8_t *ctr = NULL;
            uint64_t *ts = NULL;
            if (func_id == HUD_FUNC_SET_VISIBILITY) { ctr = &g_hud.inflight_vis[slot]; ts = &g_hud.inflight_vis_ts[slot]; }
            else if (func_id == HUD_FUNC_TEXTAREA_SET_TEXT) { ctr = &g_hud.inflight_text[slot]; ts = &g_hud.inflight_text_ts[slot]; }
            else if (func_id == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS) { ctr = &g_hud.inflight_rm[slot]; ts = &g_hud.inflight_rm_ts[slot]; }
            else if (func_id == HUD_FUNC_SWITCH_VISIBILITY) { ctr = &g_hud.inflight_sw[slot]; ts = &g_hud.inflight_sw_ts[slot]; }
            if (ctr && ts && *ctr > 0) {
                (*ctr)--;
                if (*ctr == 0) *ts = 0;
                return 1;
            }
        }
    }
    if (g_hud.oem_wait_ack && !hud_oem_is_active() && func_id == g_hud.oem_wait_func &&
        (inst_id == g_hud.oem_wait_inst ||
         (func_id == HUD_FUNC_SWITCH_VISIBILITY && inst_id == 0 && g_hud.oem_wait_sw_zero_off))) {
        hud_complete_oem_wait_ack(tnow, func_id, op_type, inst_id, "most");
        return 2;
    }
    return 0;
}

static int is_our_write_func(uint16_t func_id) {
    return func_id == HUD_FUNC_SET_VISIBILITY ||
           func_id == HUD_FUNC_RELEASE_INSTANCE ||
           func_id == HUD_FUNC_SWITCH_VISIBILITY ||
           func_id == HUD_FUNC_TEXTAREA_SET_TEXT ||
           func_id == HUD_FUNC_IMAGE_ADD_BITMAP ||
           func_id == HUD_FUNC_IMAGE_SET_LINE_COLOR ||
           func_id == HUD_FUNC_IMAGE_SET_LINE_WIDTH ||
           func_id == HUD_FUNC_IMAGE_SET_FILL_COLOR ||
           func_id == HUD_FUNC_IMAGE_SET_FILL_MODE ||
           func_id == HUD_FUNC_IMAGE_ADD_POLYGON ||
           func_id == HUD_FUNC_IMAGE_ADD_CIRCLE ||
           func_id == HUD_FUNC_IMAGE_ADD_CIRCLE_DIA ||
           func_id == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS ||
           func_id == HUD_FUNC_FRAME_ADD_ITEM;
}

static void format_hex_bytes(const uint8_t *data, uint16_t len, uint16_t max_bytes, char *out, size_t cap) {
    if (!out || cap == 0) return;
    size_t pos = 0;
    uint16_t n = len > max_bytes ? max_bytes : len;
    for (uint16_t i = 0; i < n && pos + 3 < cap; i++) {
        pos += (size_t)snprintf(out + pos, cap - pos, "%02x", data ? data[i] : 0);
    }
    if (pos == 0) snprintf(out, cap, "-");
}

static void on_net_event(uint32_t net_event, void *user_data) {
    (void)user_data;
    bridge_log("[NET_EVENT] code=0x%08x", net_event);
    event_log("[NET_EVENT] code=0x%08x", net_event);
}

static void on_most_msg(const VMost_Msg_t *msg, void *user_data) {
    (void)user_data;
    if (!msg) return;

    if (msg->fblock_id == 0xF1 && msg->inst_id == 0x06 &&
        (msg->func_id == 0x0000 || msg->func_id == 0x0001 ||
         msg->func_id == 0x0004 || msg->func_id == 0x0005) &&
        msg->op_type == VMOST_OP_STATUS && msg->data_len >= 8) {
        g_mhp_ready = 1;
        return;
    }

    if (msg->fblock_id == HUD_FBLOCK_ID) {
        if (msg->inst_id == HUD_INST_ID &&
            msg->dev_addr != 0 && msg->dev_addr != 0xFFFF) {
            g_discovered_hud_dev = msg->dev_addr;
        }
        if (msg->op_type == VMOST_OP_ERROR || msg->op_type == 0x09) {
            char hex[32];
            size_t hpos = 0;
            uint16_t ncopy = msg->data_len > 8 ? 8 : msg->data_len;
            for (uint16_t i = 0; i < ncopy && hpos + 3 < sizeof(hex); i++) {
                hpos += (size_t)snprintf(hex + hpos, sizeof(hex) - hpos, "%02x", msg->data ? msg->data[i] : 0);
            }
            if (hpos == 0) snprintf(hex, sizeof(hex), "-");
            int is_foreign_inst_err = 0;
            if ((msg->func_id == HUD_FUNC_SET_VISIBILITY ||
                 msg->func_id == HUD_FUNC_SWITCH_VISIBILITY ||
                 msg->func_id == HUD_FUNC_RELEASE_INSTANCE ||
                 msg->func_id == HUD_FUNC_TEXTAREA_SET_TEXT ||
                 msg->func_id == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS ||
                 msg->func_id == HUD_FUNC_IMAGE_ADD_BITMAP ||
                 msg->func_id == HUD_FUNC_IMAGE_ADD_POLYGON ||
                 msg->func_id == HUD_FUNC_IMAGE_ADD_CIRCLE ||
                 msg->func_id == HUD_FUNC_IMAGE_ADD_CIRCLE_DIA) &&
                msg->data && msg->data_len >= 2 && !is_our_inst(get_be16(msg->data))) {
                is_foreign_inst_err = 1;
            }
            if (!g_hud_opening && g_hud.open && !hud_oem_is_active() && !is_foreign_inst_err) {
                g_hud_err_streak++;
                int is_fatal_func = (msg->func_id == HUD_FUNC_CREATE_INSTANCE ||
                                     msg->func_id == HUD_FUNC_FRAME_ADD_ITEM ||
                                     msg->func_id == HUD_FUNC_SET_VISIBILITY ||
                                     msg->func_id == HUD_FUNC_SWITCH_VISIBILITY ||
                                     msg->func_id == HUD_FUNC_RELEASE_INSTANCE ||
                                     msg->func_id == HUD_FUNC_TERMINAL_INTERFACE);
                if (is_fatal_func || g_hud_err_streak >= 3) {
                    g_hud_error_seen = 1;
                }
            }
            bridge_log("[HUD_ERR] func=0x%04x op=0x%02x len=%u data=%s streak=%d opening=%d",
                       msg->func_id, msg->op_type, msg->data_len, hex, g_hud_err_streak, g_hud_opening);
            event_log("[HUD_ERR] func=0x%04x op=0x%02x len=%u data=%s streak=%d opening=%d street='%s' dist='%s'",
                      msg->func_id, msg->op_type, msg->data_len, hex, g_hud_err_streak, g_hud_opening,
                      g_hud.last_street, g_hud.last_dist);
            return;
        }
        if (msg->func_id == HUD_FUNC_CREATE_INSTANCE &&
            (msg->op_type == 0x0D || msg->op_type == 0x0C) &&
            msg->data && msg->data_len >= 4) {
            uint16_t handle = get_be16(msg->data);
            uint16_t inst_id = get_be16(msg->data + 2);
            if (is_our_handle(handle)) {
                g_created_inst[handle] = inst_id;
                g_created_seen[handle] = 1;
                bridge_log("[HUD_RX] CREATE handle=%u -> inst=0x%04x", (unsigned)handle, (unsigned)inst_id);
            } else if (!g_hud_opening) {
                bridge_log("[HUD_RX] EXTERNAL CREATE handle=%u inst=0x%04x",
                           (unsigned)handle, (unsigned)inst_id);
                event_log("[HUD_RX] EXTERNAL CREATE handle=%u inst=0x%04x",
                          (unsigned)handle, (unsigned)inst_id);
                if (g_hud.open && is_our_inst(inst_id)) {
                    hud_schedule_coalesced_restore(now_ms(), HUD_OEM_EXT_CREATE_COALESCE_MS);
                }
            }
            return;
        }
        if (msg->func_id == HUD_FUNC_SET_VISIBILITY) {
            if ((msg->op_type == 0x0D || msg->op_type == 0x0C) &&
                msg->data && msg->data_len >= 2) {
                uint16_t rx_inst = get_be16(msg->data);
                int ack_rc = hud_on_hw_ack(msg->func_id, msg->op_type, rx_inst);
                if (ack_rc != 0 || is_our_inst(rx_inst)) {
                    return;
                }
            }
            char hex[40];
            format_hex_bytes(msg->data, msg->data_len, 16, hex, sizeof(hex));
            bridge_log("[HUD_RX] SET_VIS inst=0x%02x op=0x%02x dev=0x%04x len=%u data=%s",
                       (unsigned)msg->inst_id, (unsigned)msg->op_type,
                       (unsigned)msg->dev_addr, (unsigned)msg->data_len, hex);
            event_log("[HUD_RX] SET_VIS inst=0x%02x op=0x%02x dev=0x%04x len=%u data=%s",
                      (unsigned)msg->inst_id, (unsigned)msg->op_type,
                      (unsigned)msg->dev_addr, (unsigned)msg->data_len, hex);
            return;
        }
        if (msg->func_id == HUD_FUNC_HUD_SELECTION &&
            (msg->op_type == VMOST_OP_STATUS || msg->op_type == 0x0D) &&
            msg->data && msg->data_len >= 2) {
            g_hud_c01_mask = get_be16(msg->data);
            g_hud_c01_valid = 1;
            bridge_log("[HUD_RX] CHUDSelection 0x0C01 = 0x%04x", (unsigned)g_hud_c01_mask);
            return;
        }
        if (msg->func_id == HUD_FUNC_IMAGE_GET_SIZE &&
            (msg->op_type == 0x0D || msg->op_type == 0x0C) &&
            msg->data && msg->data_len >= 6) {
            g_queried_inst = get_be16(msg->data);
            g_queried_w = get_be16(msg->data + 2);
            g_queried_h = get_be16(msg->data + 4);
            if (g_queried_w > 0 && g_queried_h > 0) {
                if (g_queried_inst == g_hud.icon1_id || g_queried_inst == g_hud.icon2_id) {
                    g_icon_w = g_queried_w;
                    g_icon_h = g_queried_h;
                } else if (g_queried_inst == g_hud.lane1_id || g_queried_inst == g_hud.lane2_id) {
                    g_lane_w = g_queried_w;
                    g_lane_h = g_queried_h;
                }
                bridge_log("[HUD_RX] SIZE inst=0x%04x -> %ux%u",
                           (unsigned)g_queried_inst, (unsigned)g_queried_w, (unsigned)g_queried_h);
            } else {
                bridge_log("[HUD_WARN] SIZE inst=0x%04x returned 0x0 (keeping fallback %ux%u / %ux%u)",
                           (unsigned)g_queried_inst, (unsigned)g_icon_w, (unsigned)g_icon_h,
                           (unsigned)g_lane_w, (unsigned)g_lane_h);
                event_log("[HUD_WARN] SIZE inst=0x%04x returned 0x0", (unsigned)g_queried_inst);
            }
            return;
        }
        if ((msg->op_type == 0x0D || msg->op_type == 0x0C) &&
            (msg->func_id == HUD_FUNC_SWITCH_VISIBILITY ||
             msg->func_id == HUD_FUNC_TEXTAREA_SET_TEXT ||
             msg->func_id == HUD_FUNC_IMAGE_ADD_BITMAP ||
             msg->func_id == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS ||
             msg->func_id == HUD_FUNC_RELEASE_INSTANCE) &&
            msg->data && msg->data_len >= 2) {
            uint16_t rx_inst = get_be16(msg->data);
            int ack_rc = hud_on_hw_ack(msg->func_id, msg->op_type, rx_inst);
            if (ack_rc != 0 || is_our_inst(rx_inst)) {
                return;
            }
        }
        if (msg->op_type == 0x0D && is_our_write_func(msg->func_id) &&
            (!msg->data || msg->data_len < 2 || is_our_inst(get_be16(msg->data)))) {
            return;
        }
        if (msg->func_id == HUD_FUNC_TERMINAL_INTERFACE &&
            (msg->op_type == 0x0D || msg->op_type == 0x0C)) {
            uint64_t tnow = now_ms();
            hud_expire_stale_inflight(tnow);
            if (g_hud.inflight_flush > 0) {
                g_hud.inflight_flush--;
                if (g_hud.inflight_flush == 0) g_hud.inflight_flush_ts = 0;
            } else if (g_hud.open && g_hud.oem_wait_ack && !hud_oem_is_active() &&
                       hud_is_packetized_noack_func(g_hud.oem_wait_func)) {
                hud_complete_oem_wait_ack(tnow, msg->func_id, msg->op_type, g_hud.oem_wait_inst, "mhp");
                return;
            }
            if (msg->op_type == 0x0D) {
                if (g_mhp_flush_logs >= 4) return;
                g_mhp_flush_logs++;
            }
        }
        {
            char hex[40];
            format_hex_bytes(msg->data, msg->data_len, 16, hex, sizeof(hex));
            bridge_log("[HUD_RX] inst=0x%02x func=0x%04x op=0x%02x dev=0x%04x len=%u data=%s",
                       (unsigned)msg->inst_id, (unsigned)msg->func_id,
                       (unsigned)msg->op_type, (unsigned)msg->dev_addr,
                       (unsigned)msg->data_len, hex);
            event_log("[HUD_RX] inst=0x%02x func=0x%04x op=0x%02x dev=0x%04x len=%u data=%s",
                      (unsigned)msg->inst_id, (unsigned)msg->func_id,
                      (unsigned)msg->op_type, (unsigned)msg->dev_addr,
                      (unsigned)msg->data_len, hex);
        }
        return;
    }
}

static int send_msg_type(uint16_t dev_addr, uint8_t fb, uint8_t inst, uint16_t func, uint32_t op,
                         uint32_t msg_type, const uint8_t *payload, uint16_t len) {
    static uint8_t empty_buf[4] = { 0, 0, 0, 0 };
    VMost_Msg_t m;
    memset(&m, 0, sizeof(m));
    m.dev_addr = dev_addr;
    m.fblock_id = fb;
    m.inst_id = inst;
    m.func_id = func;
    m.op_type = op;
    m.data_len = len;
    m.data = (payload && len > 0) ? (uint8_t *)payload : empty_buf;
    m.reserved_14 = msg_type;
    return vmostMostMsgSend(&m);
}

static int mhp_is_ready(void) {
    return g_mhp_ready != 0;
}

static int hud_dev_discovered(void) {
    return g_discovered_hud_dev != 0 && g_discovered_hud_dev != 0xFFFF;
}

static int all_core_created(void) {
    return g_created_seen[H_FRAME] && g_created_seen[H_DIST] &&
           g_created_seen[H_UNIT] && g_created_seen[H_STREET] &&
           g_created_seen[H_ICON1];
}

static int all_all_created(void) {
    return all_core_created() && g_created_seen[H_ICON2] &&
           g_created_seen[H_LANE1] && g_created_seen[H_LANE2];
}

static int g_in_oem_drain = 0;
static void oem_obs_drain(int vmost_fd);

static void pump_until(int vmost_fd, int duration_ms, int (*pred)(void)) {
    if (vmost_fd < 0) return;
    uint64_t end = now_ms() + (uint64_t)duration_ms;
    while (g_running && now_ms() < end) {
        if (pred && pred()) break;
        int rem = (int)(end - now_ms());
        if (rem <= 0) break;
        struct pollfd pfds[2];
        nfds_t nf = 1;
        pfds[0].fd = vmost_fd; pfds[0].events = POLLIN; pfds[0].revents = 0;
        if (g_oem.obs_fd >= 0 && !g_in_oem_drain) {
            pfds[1].fd = g_oem.obs_fd; pfds[1].events = POLLIN; pfds[1].revents = 0;
            nf = 2;
        }
        int rc = poll(pfds, nf, rem > 50 ? 50 : rem);
        if (rc > 0) {
            if (nf > 1 && (pfds[1].revents & POLLIN)) {
                oem_obs_drain(vmost_fd);
            }
            if (pfds[0].revents & POLLIN) {
                if (vmostProcessMessages() != 0) break;
            }
        } else if (rc < 0 && errno != EINTR) {
            break;
        }
    }
}

/* Matches EntryNav2 factory apnl6 MostPackOpenConnectionEventMsg:
 * dev=0x0100, fb=0xF1, inst=0x05 (EVENT_GROUP_ID_MOST_PACKETIZER_RECV),
 * func=0x0000 (EVENT_ID_MostPackOpenConnectionReq), op=0x0C (STATUS).
 */
static int send_mhp_open(uint16_t hud_dev) {
    uint8_t buf[7];
    put_be16(buf, hud_dev);
    buf[2] = HUD_FBLOCK_ID;
    buf[3] = HUD_INST_ID;
    put_be16(buf + 4, HUD_FUNC_TERMINAL_INTERFACE);
    buf[6] = 0x00;
    return send_msg_type(0x0100, 0xF1, 0x05, 0x0000, VMOST_OP_STATUS,
                         0, buf, sizeof(buf));
}

static int send_hud_create(uint16_t dev, uint16_t handle, uint8_t type, uint8_t sub, const char *name) {
    uint8_t buf[128];
    size_t nlen = strlen(name);
    if (nlen > 64) nlen = 64;
    put_be16(buf, handle);
    buf[2] = type;
    buf[3] = sub;
    buf[4] = 0x01;
    memcpy(buf + 5, name, nlen);
    buf[5 + nlen] = 0x00;
    return send_msg_type(dev, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_CREATE_INSTANCE,
                         VMOST_OP_START_RES_ACK, 2, buf, (uint16_t)(6 + nlen));
}

/* Matches EntryNav2 factory apnnavc 0x022B templates:
 * [frame_id(2B), item_id(2B), pos(1B, 0x00), role(2B)].
 */
static int send_hud_add_item(uint16_t dev, uint16_t frame_id, uint16_t item_id, uint8_t pos, uint16_t role) {
    uint8_t buf[7];
    put_be16(buf, frame_id);
    put_be16(buf + 2, item_id);
    buf[4] = pos;
    put_be16(buf + 5, role);
    return send_msg_type(dev, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_FRAME_ADD_ITEM,
                         VMOST_OP_START_RES_ACK, 2, buf, sizeof(buf));
}

static int send_hud_set_vis(uint16_t dev, uint16_t inst_id, uint8_t vis) {
    uint8_t buf[3];
    put_be16(buf, inst_id);
    buf[2] = vis;
    int rc = send_msg_type(dev, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_SET_VISIBILITY,
                           VMOST_OP_START_RESULT, 2, buf, sizeof(buf));
    if (rc == 0) hud_note_our_tx(HUD_FUNC_SET_VISIBILITY, inst_id);
    return rc;
}

static int send_hud_switch_vis(uint16_t dev, uint16_t inst1, uint16_t inst2) {
    uint8_t buf[4];
    put_be16(buf, inst1);
    put_be16(buf + 2, inst2);
    int rc = send_msg_type(dev, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_SWITCH_VISIBILITY,
                           VMOST_OP_START_RESULT, 2, buf, sizeof(buf));
    if (rc == 0) hud_note_our_tx(HUD_FUNC_SWITCH_VISIBILITY, inst1);
    return rc;
}

static int send_hud_flush(uint16_t dev) {
    int rc = vmostMostPacketizerFlush(dev, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_TERMINAL_INTERFACE, 0);
    if (rc == 0 && g_hud.open && !g_hud_opening) {
        uint64_t tnow = now_ms();
        hud_expire_stale_inflight(tnow);
        if (g_hud.inflight_flush < 255) g_hud.inflight_flush++;
        g_hud.inflight_flush_ts = tnow;
    }
    return rc;
}

static int send_hud_release(uint16_t dev, uint16_t inst_id) {
    uint8_t buf[2];
    put_be16(buf, inst_id);
    return send_msg_type(dev, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_RELEASE_INSTANCE,
                         VMOST_OP_START_RES_ACK, 2, buf, sizeof(buf));
}

static int send_hud_text(uint16_t dev, uint16_t inst_id, const char *text) {
    uint8_t buf[260];
    put_be16(buf, inst_id);
    size_t enc_len = hud_encode_most_string(text, g_force_ascii, buf + 2, sizeof(buf) - 2);
    int rc = send_msg_type(dev, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_TEXTAREA_SET_TEXT,
                           VMOST_OP_START_RES_ACK, 2, buf, (uint16_t)(2 + enc_len));
    if (rc == 0) hud_note_our_tx(HUD_FUNC_TEXTAREA_SET_TEXT, inst_id);
    return rc;
}

static int send_hud_u16_u8(uint16_t dev, uint16_t func, uint32_t op, uint16_t inst_id, uint8_t val) {
    uint8_t buf[3];
    put_be16(buf, inst_id);
    buf[2] = val;
    return send_msg_type(dev, HUD_FBLOCK_ID, HUD_INST_ID, func, op, 2, buf, sizeof(buf));
}

static int send_hud_u16(uint16_t dev, uint16_t func, uint32_t op, uint16_t inst_id) {
    uint8_t buf[2];
    put_be16(buf, inst_id);
    int rc = send_msg_type(dev, HUD_FBLOCK_ID, HUD_INST_ID, func, op, 2, buf, sizeof(buf));
    if (rc == 0 && func == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS) {
        hud_note_our_tx(HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS, inst_id);
    }
    return rc;
}

static int send_hud_polygon(uint16_t dev, uint16_t inst_id, const HudPolygonCmd *cmd) {
    uint8_t buf[512];
    if (!cmd || cmd->num_pts < 2 || 6 + cmd->num_pts * 4 > (int)sizeof(buf)) return -1;
    put_be16(buf, inst_id);
    put_be16(buf + 2, 0x0000);
    buf[4] = cmd->poly_mode;
    buf[5] = cmd->num_pts;
    for (uint8_t i = 0; i < cmd->num_pts; i++) {
        put_be16(buf + 6 + i * 4, cmd->xy[i * 2]);
        put_be16(buf + 6 + i * 4 + 2, cmd->xy[i * 2 + 1]);
    }
    return send_msg_type(dev, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_IMAGE_ADD_POLYGON,
                         VMOST_OP_START_RESULT, 2, buf, (uint16_t)(6 + cmd->num_pts * 4));
}

static int send_hud_circle(uint16_t dev, uint16_t inst_id, const HudPolygonCmd *cmd) {
    uint8_t buf[19];
    if (!cmd) return -1;
    put_be16(buf + 0, inst_id);
    put_be16(buf + 2, 0x0000);
    buf[4] = cmd->circle_type;
    put_be16(buf + 5, cmd->cx);
    put_be16(buf + 7, cmd->cy);
    put_be16(buf + 9, cmd->radius);
    put_be32(buf + 11, cmd->start_01deg);
    put_be32(buf + 15, cmd->end_01deg);
    return send_msg_type(dev, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_IMAGE_ADD_CIRCLE,
                         VMOST_OP_START_RESULT, 2, buf, sizeof(buf));
}

static void draw_poly_list(uint16_t dev, uint16_t inst_id,
                           const HudPolygonCmd *polys, uint8_t count) {
    send_hud_u16(dev, HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS, VMOST_OP_START_RESULT, inst_id);
    int cur_lw = -1, cur_lc = -1, cur_fm = -1, cur_fc = -1;
    for (uint8_t i = 0; i < count; i++) {
        const HudPolygonCmd *p = &polys[i];
        if ((int)p->line_width != cur_lw) {
            send_hud_u16_u8(dev, HUD_FUNC_IMAGE_SET_LINE_WIDTH, VMOST_OP_START_RESULT, inst_id, p->line_width);
            cur_lw = p->line_width;
        }
        if ((int)p->color != cur_lc) {
            send_hud_u16_u8(dev, HUD_FUNC_IMAGE_SET_LINE_COLOR, VMOST_OP_SET, inst_id, p->color);
            cur_lc = p->color;
        }
        if (p->kind == HUD_CMD_CIRCLE) {
            if ((int)p->fill_color != cur_fc) {
                send_hud_u16_u8(dev, HUD_FUNC_IMAGE_SET_FILL_COLOR, VMOST_OP_START_RESULT, inst_id, p->fill_color);
                cur_fc = p->fill_color;
            }
            send_hud_circle(dev, inst_id, p);
        } else {
            /* Factory apnnavc rejects FillMode outside {2,3} (-102); never emit 0. */
            uint8_t fm = (p->fill_mode == 3) ? 3 : 2;
            if ((int)fm != cur_fm) {
                send_hud_u16_u8(dev, HUD_FUNC_IMAGE_SET_FILL_MODE, VMOST_OP_START_RESULT, inst_id, fm);
                cur_fm = fm;
            }
            if ((int)p->fill_color != cur_fc) {
                send_hud_u16_u8(dev, HUD_FUNC_IMAGE_SET_FILL_COLOR, VMOST_OP_START_RESULT, inst_id, p->fill_color);
                cur_fc = p->fill_color;
            }
            send_hud_polygon(dev, inst_id, p);
        }
    }
}

static uint16_t discover_hud_dev(int vmost_fd) {
    VMost_FBlock_Registration_t *regs = calloc(1024, sizeof(VMost_FBlock_Registration_t));
    uint32_t cnt = 0;
    uint16_t found = 0;
    if (regs && vmostGetRegisteredFblocks(regs, &cnt) == 0) {
        for (uint32_t i = 0; i < cnt && i < 1024; i++) {
            if (regs[i].fblock_id == HUD_FBLOCK_ID && regs[i].inst_id == HUD_INST_ID &&
                regs[i].dev_addr != 0 && regs[i].dev_addr != 0xFFFF) {
                found = regs[i].dev_addr;
                break;
            }
        }
    }
    free(regs);
    if (found) return found;

    if (hud_dev_discovered()) {
        return g_discovered_hud_dev;
    }
    if (vmost_fd >= 0) {
        send_msg_type(0xFFFF, HUD_FBLOCK_ID, HUD_INST_ID, 0x0000, VMOST_OP_GET, 0, NULL, 0);
        pump_until(vmost_fd, 600, hud_dev_discovered);
        if (hud_dev_discovered()) {
            bridge_log("Discovered HUD 0x82/0x00 dev=0x%04x via 0xFFFF FktIDs GET",
                       (unsigned)g_discovered_hud_dev);
            return g_discovered_hud_dev;
        }
    }
    return 0x0101;
}

static void hud_session_close(int vmost_fd) {
    if (!g_hud.open && !g_hud.shadows_reg) return;
    g_stage = "hud_session_close";
    uint16_t dev = g_hud.dev ? g_hud.dev : 0x0101;

    if (g_hud.open) {
        if (hud_oem_is_active() || (g_hud.oem_wait_ack && g_hud.oem_wait_long_coalesce)) {
            /* OEM nav owns (or is mid-draw preparing) the shared HUD: never hide/release TopFrame or OEM widgets.
             * Only hide any child widgets still holding stale CarPlay content. */
            const struct { int slot; uint16_t id; } dirty_checks[] = {
                { H_DIST,   g_hud.dist_id   },
                { H_UNIT,   g_hud.unit_id   },
                { H_STREET, g_hud.street_id },
                { H_ICON1,  g_hud.icon1_id  },
                { H_ICON2,  g_hud.icon2_id  },
                { H_LANE1,  g_hud.lane1_id  },
                { H_LANE2,  g_hud.lane2_id  }
            };
            int any = 0;
            for (size_t i = 0; i < sizeof(dirty_checks) / sizeof(dirty_checks[0]); i++) {
                if (dirty_checks[i].id && g_hud.carplay_dirty[dirty_checks[i].slot]) {
                    send_hud_set_vis(dev, dirty_checks[i].id, 0);
                    any = 1;
                }
            }
            if (any) {
                send_hud_flush(dev);
                if (vmost_fd >= 0) pump_until(vmost_fd, 60, NULL);
            }
            bridge_log("HUD session close deferred release (OEM HUD active; hid_dirty=%d)", any);
        } else {
            if (g_hud.frame_id) send_hud_set_vis(dev, g_hud.frame_id, 0);
            const uint16_t rel_ids[] = {
                g_hud.lane2_id, g_hud.lane1_id,
                g_hud.icon2_id, g_hud.icon1_id,
                g_hud.street_id, g_hud.unit_id, g_hud.dist_id,
                g_hud.frame_id
            };
            int any = 0;
            for (size_t i = 0; i < sizeof(rel_ids) / sizeof(rel_ids[0]); i++) {
                if (rel_ids[i]) {
                    send_hud_release(dev, rel_ids[i]);
                    any = 1;
                }
            }
            if (any) {
                send_hud_flush(dev);
                if (vmost_fd >= 0) pump_until(vmost_fd, 400, NULL);
            }
        }
    }

    if (g_hud.shadows_reg) {
        vmostFblockShadowDeregister(HUD_FBLOCK_ID, HUD_INST_ID);
        vmostFblockShadowDeregister(0xF1, 0x06);
        vmostFblockShadowDeregister(0xF1, 0x00);
    }
    memset(&g_hud, 0, sizeof(g_hud));
    g_hud_err_streak = 0;
    bridge_log("HUD session closed cleanly");
    event_log("HUD session closed cleanly");
}

static int hud_session_open(int vmost_fd, uint16_t dev_override) {
    g_stage = "hud_session_open";
    g_hud_opening = 1;
    memset(&g_hud, 0, sizeof(g_hud));
    memset((void *)g_created_inst, 0, sizeof(g_created_inst));
    memset((void *)g_created_seen, 0, sizeof(g_created_seen));
    g_mhp_ready = 0;
    g_hud_error_seen = 0;
    g_hud_err_streak = 0;

    int s1 = vmostFblockShadowRegister(0xF1, 0x06);
    int s2 = vmostFblockShadowRegister(0xF1, 0x00);
    int s3 = vmostFblockShadowRegister(HUD_FBLOCK_ID, HUD_INST_ID);
    g_hud.shadows_reg = 1;
    pump_until(vmost_fd, 250, NULL);

    uint16_t dev = dev_override ? dev_override : discover_hud_dev(vmost_fd);
    g_hud.dev = dev;
    bridge_log("Opening HUD session dev=0x%04x shadows=(%d,%d,%d)",
               (unsigned)dev, s1, s2, s3);

    send_mhp_open(dev);
    pump_until(vmost_fd, 300, mhp_is_ready);
    bridge_log("MHP ready=%d", (int)g_mhp_ready);

    for (int attempt = 0; attempt < 2 && !all_all_created(); attempt++) {
        if (attempt > 0) {
            bridge_log("Retrying missing HUD CREATE_INSTANCE handles (attempt=%d)...", attempt + 1);
            g_mhp_ready = 0;
            send_mhp_open(dev);
            pump_until(vmost_fd, 300, mhp_is_ready);
        }
        if (!g_created_seen[H_FRAME])  send_hud_create(dev, H_FRAME,  HUD_TYPE_FRAME,    0x00, "TopFrame");
        if (!g_created_seen[H_DIST])   send_hud_create(dev, H_DIST,   HUD_TYPE_TEXTAREA, 0x00, "Distance");
        if (!g_created_seen[H_UNIT])   send_hud_create(dev, H_UNIT,   HUD_TYPE_TEXTAREA, 0x00, "Unit");
        if (!g_created_seen[H_STREET]) send_hud_create(dev, H_STREET, HUD_TYPE_TEXTAREA, 0x00, "ComingStreet");
        if (!g_created_seen[H_ICON1])  send_hud_create(dev, H_ICON1,  HUD_TYPE_IMAGE,    0x00, "1.GuidingIcon");
        if (!g_created_seen[H_ICON2])  send_hud_create(dev, H_ICON2,  HUD_TYPE_IMAGE,    0x00, "2.GuidingIcon");
        if (!g_created_seen[H_LANE1])  send_hud_create(dev, H_LANE1,  HUD_TYPE_IMAGE,    0x00, "1.LaneGuidance");
        if (!g_created_seen[H_LANE2])  send_hud_create(dev, H_LANE2,  HUD_TYPE_IMAGE,    0x00, "2.LaneGuidance");

        int frc = send_hud_flush(dev);
        if (frc != 0) bridge_log("Flush(create) -> %d (%s)", frc, vmostErrToString(frc));
        pump_until(vmost_fd, 4500, all_core_created);
        if (all_core_created()) {
            if (!all_all_created()) {
                /* Brief settle for optional 2nd buffer / lanes without stalling 3.9s if unsupported */
                pump_until(vmost_fd, 400, all_all_created);
            }
            break;
        }
    }

    g_hud.frame_id  = g_created_seen[H_FRAME]  ? g_created_inst[H_FRAME]  : 0;
    g_hud.dist_id   = g_created_seen[H_DIST]   ? g_created_inst[H_DIST]   : 0;
    g_hud.unit_id   = g_created_seen[H_UNIT]   ? g_created_inst[H_UNIT]   : 0;
    g_hud.street_id = g_created_seen[H_STREET] ? g_created_inst[H_STREET] : 0;
    g_hud.icon1_id  = g_created_seen[H_ICON1]  ? g_created_inst[H_ICON1]  : 0;
    g_hud.icon2_id  = g_created_seen[H_ICON2]  ? g_created_inst[H_ICON2]  : 0;
    g_hud.lane1_id  = g_created_seen[H_LANE1]  ? g_created_inst[H_LANE1]  : 0;
    g_hud.lane2_id  = g_created_seen[H_LANE2]  ? g_created_inst[H_LANE2]  : 0;
    g_hud.open = 1;

    if (!all_core_created()) {
        bridge_log("HUD open FAILED: missing core InstanceIDs (frame=%u dist=%u unit=%u street=%u icon1=%u)",
                   g_hud.frame_id, g_hud.dist_id, g_hud.unit_id, g_hud.street_id, g_hud.icon1_id);
        g_hud_opening = 0;
        hud_session_close(vmost_fd);
        return -1;
    }
    g_hud_opening = 0;
    g_hud_error_seen = 0;
    g_hud_err_streak = 0;
    g_factory_busy_until_ms = 0;

    send_hud_add_item(dev, g_hud.frame_id, g_hud.dist_id,   0x00, HUD_FRAME_ROLE_DISTANCE);
    send_hud_add_item(dev, g_hud.frame_id, g_hud.unit_id,   0x00, HUD_FRAME_ROLE_UNIT);
    send_hud_add_item(dev, g_hud.frame_id, g_hud.street_id, 0x00, HUD_FRAME_ROLE_COMING_STREET);
    send_hud_add_item(dev, g_hud.frame_id, g_hud.icon1_id,  0x00, HUD_FRAME_ROLE_IMAGE);
    if (g_hud.icon2_id) send_hud_add_item(dev, g_hud.frame_id, g_hud.icon2_id, 0x00, HUD_FRAME_ROLE_IMAGE);
    if (g_hud.lane1_id) send_hud_add_item(dev, g_hud.frame_id, g_hud.lane1_id, 0x00, HUD_FRAME_ROLE_IMAGE);
    if (g_hud.lane2_id) send_hud_add_item(dev, g_hud.frame_id, g_hud.lane2_id, 0x00, HUD_FRAME_ROLE_IMAGE);

    send_hud_u16(dev, HUD_FUNC_IMAGE_GET_SIZE, VMOST_OP_START_RES_ACK, g_hud.icon1_id);
    if (g_hud.lane1_id) {
        send_hud_u16(dev, HUD_FUNC_IMAGE_GET_SIZE, VMOST_OP_START_RES_ACK, g_hud.lane1_id);
    }
    if (!g_hud_c01_valid) {
        send_msg_type(dev, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_HUD_SELECTION, VMOST_OP_GET, 0, NULL, 0);
    }

    oem_obs_drain(vmost_fd);
    g_hud.icon_front = g_hud.icon1_id;
    g_hud.lane_front = g_hud.lane1_id;
    if (!hud_oem_is_active() && !g_hud.oem_wait_ack) {
        send_hud_set_vis(dev, g_hud.dist_id, g_cfg.show_distance ? 1 : 0);
        send_hud_set_vis(dev, g_hud.unit_id, g_cfg.show_distance ? 1 : 0);
        send_hud_set_vis(dev, g_hud.street_id, g_cfg.show_street ? 1 : 0);
        send_hud_set_vis(dev, g_hud.icon1_id, 0);
        if (g_hud.icon2_id) send_hud_set_vis(dev, g_hud.icon2_id, 0);
        if (g_hud.lane1_id) send_hud_set_vis(dev, g_hud.lane1_id, 0);
        if (g_hud.lane2_id) send_hud_set_vis(dev, g_hud.lane2_id, 0);
        g_hud.need_full_restore = 0;
    } else {
        g_hud.need_full_restore = 1;
    }
    send_hud_flush(dev);
    pump_until(vmost_fd, 150, NULL);

    bridge_log("HUD ready: frame=0x%04x icon=(0x%04x,0x%04x %ux%u) lane=(0x%04x,0x%04x %ux%u)",
               g_hud.frame_id, g_hud.icon1_id, g_hud.icon2_id, g_icon_w, g_icon_h,
               g_hud.lane1_id, g_hud.lane2_id, g_lane_w, g_lane_h);
    event_log("HUD ready: frame=0x%04x icon=(0x%04x,0x%04x %ux%u) lane=(0x%04x,0x%04x %ux%u)",
              g_hud.frame_id, g_hud.icon1_id, g_hud.icon2_id, g_icon_w, g_icon_h,
              g_hud.lane1_id, g_hud.lane2_id, g_lane_w, g_lane_h);
    return 0;
}

static void hud_session_render_frame(int vmost_fd, const HudRenderFrame *frame, int force_full) {
    if (!g_hud.open || !frame || !frame->visible) return;
    if (hud_oem_is_active()) return;
    if (!force_full && frame->content_hash == g_hud.last_hash) return;
    g_stage = "hud_session_render";

    uint16_t dev = g_hud.dev;
    int icon_changed = (frame->icon_hash != g_hud.last_icon_hash);
    int street_changed = (strcmp(g_hud.last_street, frame->street_text) != 0);

    /* GuidingIcon (120x72): redraw on geometry change OR explicit full restore/refresh */
    if (force_full || icon_changed) {
        uint16_t icon_back = (g_hud.icon2_id && g_hud.icon_front == g_hud.icon1_id)
                                 ? g_hud.icon2_id
                                 : g_hud.icon1_id;
        int icon_double = (g_hud.icon2_id != 0 && icon_back != g_hud.icon_front);
        if (!icon_double || force_full) {
            send_hud_set_vis(dev, icon_back, 0);
        }
        draw_poly_list(dev, icon_back, frame->icon_polys, frame->icon_poly_count);
        hud_mark_carplay_dirty(icon_back);
        if (icon_double && !force_full) {
            send_hud_switch_vis(dev, g_hud.icon_front, icon_back);
            g_hud.icon_front = icon_back;
        } else {
            /* Show new buffer first so periodic refresh never flashes a blank frame */
            send_hud_set_vis(dev, icon_back, 1);
            if (icon_double) {
                send_hud_set_vis(dev, g_hud.icon_front, 0);
            }
            g_hud.icon_front = icon_back;
        }
        g_hud.icon_was_visible = 1;
        g_hud.last_icon_hash = frame->icon_hash;
    }

    /* Separate LaneGuidance (184x17) slot: kept hidden when composited inside GuidingIcon */
    if (g_hud.lane1_id && (force_full || frame->lane_hash != g_hud.last_lane_hash)) {
        if (frame->lane_visible && frame->lane_poly_count > 0) {
            uint16_t lane_back = (g_hud.lane2_id && g_hud.lane_front == g_hud.lane1_id)
                                     ? g_hud.lane2_id
                                     : g_hud.lane1_id;
            int lane_double = (g_hud.lane2_id != 0 && g_hud.lane_was_visible && lane_back != g_hud.lane_front);
            if (!lane_double && g_hud.lane_was_visible) {
                send_hud_set_vis(dev, lane_back, 0);
            }
            draw_poly_list(dev, lane_back, frame->lane_polys, frame->lane_poly_count);
            hud_mark_carplay_dirty(lane_back);
            if (lane_double && !force_full) {
                send_hud_switch_vis(dev, g_hud.lane_front, lane_back);
                g_hud.lane_front = lane_back;
            } else {
                if (g_hud.lane2_id) {
                    uint16_t other = (lane_back == g_hud.lane1_id) ? g_hud.lane2_id : g_hud.lane1_id;
                    send_hud_set_vis(dev, other, 0);
                }
                send_hud_set_vis(dev, lane_back, 1);
                g_hud.lane_front = lane_back;
            }
            g_hud.lane_was_visible = 1;
        } else if (g_hud.lane_was_visible || force_full) {
            send_hud_set_vis(dev, g_hud.lane1_id, 0);
            if (g_hud.lane2_id) send_hud_set_vis(dev, g_hud.lane2_id, 0);
            g_hud.carplay_dirty[H_LANE1] = 0;
            g_hud.carplay_dirty[H_LANE2] = 0;
            g_hud.lane_was_visible = 0;
        }
        g_hud.last_lane_hash = frame->lane_hash;
    }

    /* Update text fields on change, OR re-send enabled fields during full restore/refresh */
    if (g_cfg.show_distance) {
        if (force_full || strcmp(g_hud.last_dist, frame->dist_text) != 0) {
            send_hud_text(dev, g_hud.dist_id, frame->dist_text);
            hud_mark_carplay_dirty(g_hud.dist_id);
            snprintf(g_hud.last_dist, sizeof(g_hud.last_dist), "%s", frame->dist_text);
        }
        if (force_full || strcmp(g_hud.last_unit, frame->unit_text) != 0) {
            send_hud_text(dev, g_hud.unit_id, frame->unit_text);
            hud_mark_carplay_dirty(g_hud.unit_id);
            snprintf(g_hud.last_unit, sizeof(g_hud.last_unit), "%s", frame->unit_text);
        }
    } else {
        g_hud.last_dist[0] = '\0';
        g_hud.last_unit[0] = '\0';
        g_hud.carplay_dirty[H_DIST] = 0;
        g_hud.carplay_dirty[H_UNIT] = 0;
    }
    if (g_cfg.show_street) {
        if (force_full || strcmp(g_hud.last_street, frame->street_text) != 0) {
            send_hud_text(dev, g_hud.street_id, frame->street_text);
            hud_mark_carplay_dirty(g_hud.street_id);
            snprintf(g_hud.last_street, sizeof(g_hud.last_street), "%s", frame->street_text);
        }
    } else {
        g_hud.last_street[0] = '\0';
        g_hud.carplay_dirty[H_STREET] = 0;
    }

    /* Assert frame visibility on initial draw, full restore, or maneuver/street change
     * (never on 1Hz distance-only ticks). Self-heals if anything externally hid TopFrame. */
    if (g_hud.last_hash == 0 || force_full || icon_changed || street_changed) {
        send_hud_set_vis(dev, g_hud.frame_id, 1);
        g_hud.frame_hidden_for_oem = 0;
        send_hud_set_vis(dev, g_hud.dist_id, g_cfg.show_distance ? 1 : 0);
        send_hud_set_vis(dev, g_hud.unit_id, g_cfg.show_distance ? 1 : 0);
        send_hud_set_vis(dev, g_hud.street_id, g_cfg.show_street ? 1 : 0);
        if (g_hud.icon_front) send_hud_set_vis(dev, g_hud.icon_front, 1);
        if (g_hud.lane_was_visible && g_hud.lane_front) {
            send_hud_set_vis(dev, g_hud.lane_front, 1);
        }
    }

    int frc = send_hud_flush(dev);
    if (frc != 0) {
        bridge_log("Flush(render) -> %d (%s)", frc, vmostErrToString(frc));
        event_log("Flush(render) -> %d (%s)", frc, vmostErrToString(frc));
    } else {
        g_hud_err_streak = 0;
    }
    g_hud.last_hash = frame->content_hash;
    pump_until(vmost_fd, 60, NULL);
}

static int bind_unix_sock(const char *path, int type, int do_listen) {
    unlink(path);
    int fd = socket(AF_UNIX, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }
    set_fd_cloexec_nonblock(fd, 1);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    if (bind(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind");
        close(fd);
        return -1;
    }
    chmod(path, 0666);
    if (do_listen && listen(fd, HUD_LOG_MAX_CLIENTS) != 0) {
        perror("listen");
        close(fd);
        return -1;
    }
    return fd;
}

static int bind_rgd_socket(void) {
    return bind_unix_sock(CARPLAY_RGD_SOCK_PATH, SOCK_DGRAM, 0);
}

static void bind_log_sockets(void) {
    g_log_stream_listen_fd = bind_unix_sock(HUD_LOG_STREAM_SOCK_PATH, SOCK_STREAM, 1);
    g_log_ingest_fd = bind_unix_sock(HUD_LOG_INGEST_SOCK_PATH, SOCK_DGRAM, 0);
}

static void close_log_sockets(void) {
    for (int i = 0; i < HUD_LOG_MAX_CLIENTS; i++) {
        if (g_log_clients[i] >= 0) {
            close(g_log_clients[i]);
            g_log_clients[i] = -1;
        }
    }
    if (g_log_stream_listen_fd >= 0) {
        close(g_log_stream_listen_fd);
        g_log_stream_listen_fd = -1;
        unlink(HUD_LOG_STREAM_SOCK_PATH);
    }
    if (g_log_ingest_fd >= 0) {
        close(g_log_ingest_fd);
        g_log_ingest_fd = -1;
        unlink(HUD_LOG_INGEST_SOCK_PATH);
    }
}

static int hud_oem_child_recently_wrote(uint16_t inst_id, uint64_t tnow) {
    if (!g_hud.open || inst_id == 0) return 0;
    int slot = our_inst_slot(inst_id);
    if (slot <= 0 || slot >= H_MAX) return 0;
    uint64_t ts = g_hud.oem_child_write_ms[slot];
    return (ts != 0 && tnow >= ts && (tnow - ts) <= HUD_OEM_CHILD_WRITE_WINDOW_MS) ? 1 : 0;
}

static void hud_oem_clear_yield_tracking(void) {
    memset(g_hud.oem_child_write_ms, 0, sizeof(g_hud.oem_child_write_ms));
    memset(g_hud.oem_hid_by_yield, 0, sizeof(g_hud.oem_hid_by_yield));
    g_hud.oem_last_icon_id = 0;
    g_hud.frame_hidden_for_oem = 0;
}

static void hud_yield_hide_child(int slot, uint16_t inst_id, unsigned bit, unsigned *mask) {
    if (!inst_id || slot <= 0 || slot >= H_MAX) return;
    send_hud_set_vis(g_hud.dev, inst_id, 0);
    g_hud.carplay_dirty[slot] = 0;
    g_hud.oem_hid_by_yield[slot] = 1;
    *mask |= bit;
}

static void hud_hide_stale_children_on_shared_yield(int vmost_fd, uint64_t tnow, int only_dirty) {
    if (!g_hud.open || g_hud.frame_id == 0) return;
    unsigned mask = 0;
    unsigned unhide_mask = 0;
    uint16_t kept_icon = 0;

    if (only_dirty) {
        /* TopFrame was already active for OEM (e.g. repeated 0x0204 vis=1 during a >2s alert):
         * only hide widgets still flagged carplay_dirty; never re-hide OEM's own aged widgets. */
        if (g_hud.dist_id   && g_hud.carplay_dirty[H_DIST])   hud_yield_hide_child(H_DIST,   g_hud.dist_id,   0x01u, &mask);
        if (g_hud.unit_id   && g_hud.carplay_dirty[H_UNIT])   hud_yield_hide_child(H_UNIT,   g_hud.unit_id,   0x02u, &mask);
        if (g_hud.street_id && g_hud.carplay_dirty[H_STREET]) hud_yield_hide_child(H_STREET, g_hud.street_id, 0x04u, &mask);
        if (g_hud.icon1_id  && g_hud.carplay_dirty[H_ICON1])  hud_yield_hide_child(H_ICON1,  g_hud.icon1_id,  0x08u, &mask);
        if (g_hud.icon2_id  && g_hud.carplay_dirty[H_ICON2])  hud_yield_hide_child(H_ICON2,  g_hud.icon2_id,  0x10u, &mask);
        if (g_hud.lane1_id  && g_hud.carplay_dirty[H_LANE1])  hud_yield_hide_child(H_LANE1,  g_hud.lane1_id,  0x20u, &mask);
        if (g_hud.lane2_id  && g_hud.carplay_dirty[H_LANE2])  hud_yield_hide_child(H_LANE2,  g_hud.lane2_id,  0x40u, &mask);
    } else {
        if (g_hud.dist_id) {
            if (!hud_oem_child_recently_wrote(g_hud.dist_id, tnow) || g_hud.carplay_dirty[H_DIST]) {
                hud_yield_hide_child(H_DIST, g_hud.dist_id, 0x01u, &mask);
            } else if (!g_cfg.show_distance) {
                send_hud_set_vis(g_hud.dev, g_hud.dist_id, 1);
                g_hud.oem_hid_by_yield[H_DIST] = 0;
                unhide_mask |= 0x01u;
            }
        }
        if (g_hud.unit_id) {
            if (!hud_oem_child_recently_wrote(g_hud.unit_id, tnow) || g_hud.carplay_dirty[H_UNIT]) {
                hud_yield_hide_child(H_UNIT, g_hud.unit_id, 0x02u, &mask);
            } else if (!g_cfg.show_distance) {
                send_hud_set_vis(g_hud.dev, g_hud.unit_id, 1);
                g_hud.oem_hid_by_yield[H_UNIT] = 0;
                unhide_mask |= 0x02u;
            }
        }
        if (g_hud.street_id) {
            if (!hud_oem_child_recently_wrote(g_hud.street_id, tnow) || g_hud.carplay_dirty[H_STREET]) {
                hud_yield_hide_child(H_STREET, g_hud.street_id, 0x04u, &mask);
            } else if (!g_cfg.show_street) {
                send_hud_set_vis(g_hud.dev, g_hud.street_id, 1);
                g_hud.oem_hid_by_yield[H_STREET] = 0;
                unhide_mask |= 0x04u;
            }
        }
        int i1_oem = hud_oem_child_recently_wrote(g_hud.icon1_id, tnow) && !g_hud.carplay_dirty[H_ICON1];
        int i2_oem = hud_oem_child_recently_wrote(g_hud.icon2_id, tnow) && !g_hud.carplay_dirty[H_ICON2];
        if (i1_oem && !i2_oem) {
            kept_icon = g_hud.icon1_id;
            hud_yield_hide_child(H_ICON2, g_hud.icon2_id, 0x10u, &mask);
        } else if (i2_oem && !i1_oem) {
            kept_icon = g_hud.icon2_id;
            hud_yield_hide_child(H_ICON1, g_hud.icon1_id, 0x08u, &mask);
        } else if (i1_oem && i2_oem) {
            /* Both icon buffers touched within window: keep only the most recent OEM icon. */
            if (g_hud.oem_last_icon_id == g_hud.icon2_id && g_hud.icon2_id) {
                kept_icon = g_hud.icon2_id;
                hud_yield_hide_child(H_ICON1, g_hud.icon1_id, 0x08u, &mask);
            } else if (g_hud.icon1_id) {
                kept_icon = g_hud.icon1_id;
                hud_yield_hide_child(H_ICON2, g_hud.icon2_id, 0x10u, &mask);
            }
        } else {
            /* Cached same-icon Type-A warning or high-priority queue race (TopFrame vis=1 before 0x0220):
             * hide every icon buffer currently holding CarPlay polygons so CarPlay arrow never overlaps. */
            if (g_hud.icon1_id && g_hud.carplay_dirty[H_ICON1]) {
                hud_yield_hide_child(H_ICON1, g_hud.icon1_id, 0x08u, &mask);
            }
            if (g_hud.icon2_id && g_hud.carplay_dirty[H_ICON2]) {
                hud_yield_hide_child(H_ICON2, g_hud.icon2_id, 0x10u, &mask);
            }
        }
        /* If OEM drew into an icon buffer CarPlay had left hidden (back-buffer or pre-first-frame),
         * ensure it is visible. */
        if (kept_icon != 0 && (kept_icon != g_hud.icon_front || !g_hud.icon_was_visible)) {
            send_hud_set_vis(g_hud.dev, kept_icon, 1);
            g_hud.icon_front = kept_icon;
            g_hud.icon_was_visible = 1;
            unhide_mask |= (kept_icon == g_hud.icon1_id) ? 0x08u : 0x10u;
        }
        if (g_hud.lane1_id && (!hud_oem_child_recently_wrote(g_hud.lane1_id, tnow) || g_hud.carplay_dirty[H_LANE1])) {
            hud_yield_hide_child(H_LANE1, g_hud.lane1_id, 0x20u, &mask);
        }
        if (g_hud.lane2_id && (!hud_oem_child_recently_wrote(g_hud.lane2_id, tnow) || g_hud.carplay_dirty[H_LANE2])) {
            hud_yield_hide_child(H_LANE2, g_hud.lane2_id, 0x40u, &mask);
        }
    }

    if (mask != 0 || unhide_mask != 0) {
        send_hud_flush(g_hud.dev);
        pump_until(vmost_fd, 20, NULL);
        bridge_log("[HUD_OEM_YIELD] shared frame 0x%04x: hid=0x%02x unhid=0x%02x kept_icon=0x%04x",
                   (unsigned)g_hud.frame_id, mask, unhide_mask, (unsigned)kept_icon);
        event_log("[HUD_OEM_YIELD] shared frame 0x%04x: hid=0x%02x unhid=0x%02x kept_icon=0x%04x",
                  (unsigned)g_hud.frame_id, mask, unhide_mask, (unsigned)kept_icon);
    }
}

static void hud_oem_apply_yield_frame(int vmost_fd, uint16_t oem_frame_inst, int already_active_this_frame) {
    if (!g_hud.open || g_hud.frame_id == 0) return;
    /* Update restore/ack state BEFORE flushing/pumping so nothing can clobber subsequent events. */
    g_hud.need_full_restore = 1;
    g_hud.oem_wait_ack = 0;
    g_hud.oem_wait_long_coalesce = 0;
    g_hud.oem_wait_deadline_ms = 0;
    g_hud.restore_at_ms = 0;
    if (oem_frame_inst != g_hud.frame_id) {
        if (!g_hud.frame_hidden_for_oem) {
            g_hud.frame_hidden_for_oem = 1;
            send_hud_set_vis(g_hud.dev, g_hud.frame_id, 0);
            send_hud_flush(g_hud.dev);
            pump_until(vmost_fd, 20, NULL);
        }
    } else {
        hud_hide_stale_children_on_shared_yield(vmost_fd, now_ms(), already_active_this_frame);
    }
}

static void hud_oem_handle_event(int vmost_fd, const HudOemEvent *ev) {
    if (!ev || ev->magic[0] != HUD_OEM_MAGIC_0 || ev->magic[1] != HUD_OEM_MAGIC_1) return;
    g_oem.ever_seen = 1;
    g_oem.rx_events++;

    int was_active = hud_oem_is_active();
    if (ev->kind == HUD_OEM_EV_RESET) {
        int was_wait_ack = g_hud.oem_wait_ack;
        g_oem.active_count = 0;
        hud_oem_clear_yield_tracking();
        g_hud.oem_wait_ack = 0;
        g_hud.oem_wait_long_coalesce = 0;
        g_hud.oem_wait_deadline_ms = 0;
        if (g_hud.open && (was_active || was_wait_ack)) {
            g_hud.need_full_restore = 1;
            g_hud.restore_at_ms = 0;
        }
        bridge_log("[HUD_OEM_RESET] apnl6 restarted -> cleared OEM hold (was_active=%d)", was_active);
        event_log("[HUD_OEM_RESET] apnl6 restarted -> cleared OEM hold (was_active=%d)", was_active);
    } else if (ev->kind == HUD_OEM_EV_SET_VIS) {
        if (ev->val != 0) {
            int already_active_this_frame = (hud_oem_find_active(ev->obj_inst) >= 0);
            hud_oem_add_active(ev->obj_inst);
            if (hud_oem_is_active()) {
                if (!was_active) {
                    bridge_log("[HUD_OEM_YIELD] apnl6 0x0204 inst=0x%04x op=0x%02x vis=%u -> yielding HUD",
                               (unsigned)ev->obj_inst, (unsigned)ev->op_type, (unsigned)ev->val);
                    event_log("[HUD_OEM_YIELD] apnl6 0x0204 inst=0x%04x op=0x%02x vis=%u -> yielding HUD",
                              (unsigned)ev->obj_inst, (unsigned)ev->op_type, (unsigned)ev->val);
                }
                hud_oem_apply_yield_frame(vmost_fd, ev->obj_inst, already_active_this_frame);
            }
        } else {
            hud_oem_remove_active(ev->obj_inst);
            if (was_active && !hud_oem_is_active()) {
                bridge_log("[HUD_OEM_CLEAR] apnl6 0x0204 inst=0x%04x vis=0 -> OEM clear; waiting HW ack",
                           (unsigned)ev->obj_inst);
                event_log("[HUD_OEM_CLEAR] apnl6 0x0204 inst=0x%04x vis=0 -> OEM clear; waiting HW ack",
                          (unsigned)ev->obj_inst);
                hud_oem_clear_yield_tracking();
                if (g_hud.open) {
                    hud_wait_oem_ack_ex(now_ms(), HUD_FUNC_SET_VISIBILITY, ev->obj_inst, 0);
                }
            } else if (!was_active && g_hud.open && g_hud.frame_id != 0 && ev->obj_inst == g_hud.frame_id) {
                bridge_log("[HUD_OEM_SHARED_HIDE] apnl6 0x0204 inst=0x%04x vis=0 -> waiting HW ack",
                           (unsigned)ev->obj_inst);
                event_log("[HUD_OEM_SHARED_HIDE] apnl6 0x0204 inst=0x%04x vis=0 -> waiting HW ack",
                          (unsigned)ev->obj_inst);
                hud_wait_oem_ack_ex(now_ms(), HUD_FUNC_SET_VISIBILITY, ev->obj_inst, 0);
            }
        }
    } else if (ev->kind == HUD_OEM_EV_RELEASE) {
        hud_oem_remove_active(ev->obj_inst);
        if (was_active && !hud_oem_is_active()) {
            bridge_log("[HUD_OEM_CLEAR] apnl6 0x0203 inst=0x%04x released -> OEM clear; waiting HW ack",
                       (unsigned)ev->obj_inst);
            event_log("[HUD_OEM_CLEAR] apnl6 0x0203 inst=0x%04x released -> OEM clear; waiting HW ack",
                      (unsigned)ev->obj_inst);
            hud_oem_clear_yield_tracking();
            if (g_hud.open) {
                hud_wait_oem_ack_ex(now_ms(), HUD_FUNC_RELEASE_INSTANCE, ev->obj_inst, 0);
            }
        }
    } else if (ev->kind == HUD_OEM_EV_SWITCH_VIS) {
        int already_active_this_frame = (ev->extra_inst != 0 && hud_oem_find_active(ev->extra_inst) >= 0);
        if (ev->obj_inst != 0) {
            hud_oem_remove_active(ev->obj_inst);
        }
        if (ev->extra_inst != 0) {
            hud_oem_add_active(ev->extra_inst);
        }
        if (hud_oem_is_active() && ev->extra_inst != 0) {
            if (!was_active) {
                bridge_log("[HUD_OEM_YIELD] apnl6 0x020e off=0x%04x on=0x%04x -> yielding HUD",
                           (unsigned)ev->obj_inst, (unsigned)ev->extra_inst);
                event_log("[HUD_OEM_YIELD] apnl6 0x020e off=0x%04x on=0x%04x -> yielding HUD",
                          (unsigned)ev->obj_inst, (unsigned)ev->extra_inst);
            }
            hud_oem_apply_yield_frame(vmost_fd, ev->extra_inst, already_active_this_frame);
        } else if (was_active && !hud_oem_is_active()) {
            bridge_log("[HUD_OEM_CLEAR] apnl6 0x020e off=0x%04x on=0x%04x -> OEM clear; waiting HW ack",
                       (unsigned)ev->obj_inst, (unsigned)ev->extra_inst);
            event_log("[HUD_OEM_CLEAR] apnl6 0x020e off=0x%04x on=0x%04x -> OEM clear; waiting HW ack",
                      (unsigned)ev->obj_inst, (unsigned)ev->extra_inst);
            hud_oem_clear_yield_tracking();
            if (g_hud.open) {
                hud_wait_oem_ack_ex(now_ms(), HUD_FUNC_SWITCH_VISIBILITY, ev->obj_inst, 0);
            }
        } else if (!was_active && !hud_oem_is_active() && g_hud.open && g_hud.frame_id != 0 &&
                   ev->obj_inst == g_hud.frame_id) {
            bridge_log("[HUD_OEM_SHARED_HIDE] apnl6 0x020e off=0x%04x on=0x%04x -> waiting HW ack",
                       (unsigned)ev->obj_inst, (unsigned)ev->extra_inst);
            event_log("[HUD_OEM_SHARED_HIDE] apnl6 0x020e off=0x%04x on=0x%04x -> waiting HW ack",
                      (unsigned)ev->obj_inst, (unsigned)ev->extra_inst);
            hud_wait_oem_ack_ex(now_ms(), HUD_FUNC_SWITCH_VISIBILITY, ev->obj_inst, 0);
        }
    } else if (ev->kind == HUD_OEM_EV_CHILD_TOUCH) {
        uint64_t tnow = now_ms();
        if (g_hud.open && ev->func_id == HUD_FUNC_TEXTAREA_SET_TEXT) {
            int slot = our_inst_slot(ev->obj_inst);
            if (slot > 0 && slot < H_MAX) {
                g_hud.oem_child_write_ms[slot] = tnow;
                g_hud.carplay_dirty[slot] = 0;
                if (hud_oem_is_active() && g_hud.oem_hid_by_yield[slot]) {
                    /* High-priority queue race self-heal: TopFrame vis=1 beat 0x0210,
                     * so we hid this TextArea on yield; re-show it now that OEM wrote it. */
                    send_hud_set_vis(g_hud.dev, ev->obj_inst, 1);
                    send_hud_flush(g_hud.dev);
                    g_hud.oem_hid_by_yield[slot] = 0;
                    bridge_log("[HUD_OEM_UNHIDE] apnl6 late 0x0210 inst=0x%04x -> restored OEM visibility",
                               (unsigned)ev->obj_inst);
                    event_log("[HUD_OEM_UNHIDE] apnl6 late 0x0210 inst=0x%04x -> restored OEM visibility",
                              (unsigned)ev->obj_inst);
                }
            }
            if (!was_active && !hud_oem_is_active() && slot > 0 && ev->obj_inst != g_hud.frame_id) {
                bridge_log("[HUD_OEM_CHILD_TOUCH] apnl6 func=0x%04x inst=0x%04x -> waiting HW ack",
                           (unsigned)ev->func_id, (unsigned)ev->obj_inst);
                event_log("[HUD_OEM_CHILD_TOUCH] apnl6 func=0x%04x inst=0x%04x -> waiting HW ack",
                          (unsigned)ev->func_id, (unsigned)ev->obj_inst);
                hud_wait_oem_ack_ex(tnow, ev->func_id, ev->obj_inst, 1);
            }
        } else if (g_hud.open && ev->func_id == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS) {
            int slot = our_inst_slot(ev->obj_inst);
            if (slot > 0 && slot < H_MAX) {
                g_hud.oem_child_write_ms[slot] = tnow;
                g_hud.carplay_dirty[slot] = 0;
                if (ev->obj_inst == g_hud.icon1_id || ev->obj_inst == g_hud.icon2_id) {
                    g_hud.oem_last_icon_id = ev->obj_inst;
                }
            }
            if (!was_active && !hud_oem_is_active() && slot > 0 && ev->obj_inst != g_hud.frame_id) {
                bridge_log("[HUD_OEM_CHILD_TOUCH] apnl6 func=0x%04x inst=0x%04x -> waiting HW ack",
                           (unsigned)ev->func_id, (unsigned)ev->obj_inst);
                event_log("[HUD_OEM_CHILD_TOUCH] apnl6 func=0x%04x inst=0x%04x -> waiting HW ack",
                          (unsigned)ev->func_id, (unsigned)ev->obj_inst);
                hud_wait_oem_ack_ex(tnow, ev->func_id, ev->obj_inst, 1);
            }
        } else if (g_hud.open && (ev->func_id == HUD_FUNC_IMAGE_ADD_BITMAP ||
                                  ev->func_id == HUD_FUNC_IMAGE_ADD_POLYGON ||
                                  ev->func_id == HUD_FUNC_IMAGE_ADD_CIRCLE ||
                                  ev->func_id == HUD_FUNC_IMAGE_ADD_CIRCLE_DIA)) {
            int slot = our_inst_slot(ev->obj_inst);
            if (slot > 0 && slot < H_MAX) {
                g_hud.oem_child_write_ms[slot] = tnow;
                g_hud.carplay_dirty[slot] = 0;
                if (ev->obj_inst == g_hud.icon1_id || ev->obj_inst == g_hud.icon2_id) {
                    g_hud.oem_last_icon_id = ev->obj_inst;
                }
                if (hud_oem_is_active() && g_hud.oem_hid_by_yield[slot]) {
                    /* High-priority queue race self-heal: TopFrame vis=1 beat OEM polygon draw,
                     * so we hid this Image on yield; re-show it once OEM draws into it. */
                    send_hud_set_vis(g_hud.dev, ev->obj_inst, 1);
                    send_hud_flush(g_hud.dev);
                    g_hud.oem_hid_by_yield[slot] = 0;
                    if (ev->obj_inst == g_hud.icon1_id || ev->obj_inst == g_hud.icon2_id) {
                        g_hud.icon_front = ev->obj_inst;
                        g_hud.icon_was_visible = 1;
                    }
                    bridge_log("[HUD_OEM_UNHIDE] apnl6 late 0x%04x inst=0x%04x -> restored OEM visibility",
                               (unsigned)ev->func_id, (unsigned)ev->obj_inst);
                    event_log("[HUD_OEM_UNHIDE] apnl6 late 0x%04x inst=0x%04x -> restored OEM visibility",
                              (unsigned)ev->func_id, (unsigned)ev->obj_inst);
                }
                if (!was_active && !hud_oem_is_active() && ev->obj_inst != g_hud.frame_id) {
                    /* Extend coalesce window while OEM polygon/circle draw burst is in flight
                     * without clobbering any pending oem_wait_ack. */
                    hud_schedule_coalesced_restore(tnow, HUD_OEM_CHILD_TOUCH_COALESCE_MS);
                }
            }
        } else if (g_hud.open && ev->func_id == HUD_FUNC_SWITCH_VISIBILITY) {
            uint16_t inst_off = ev->obj_inst;
            uint16_t inst_on  = ev->extra_inst;
            int off_slot = our_inst_slot(inst_off);
            int on_slot  = our_inst_slot(inst_on);
            if (on_slot > 0 && on_slot < H_MAX) {
                g_hud.oem_child_write_ms[on_slot] = tnow;
                g_hud.carplay_dirty[on_slot] = 0;
                g_hud.oem_hid_by_yield[on_slot] = 0;
                if (inst_on == g_hud.icon1_id || inst_on == g_hud.icon2_id) {
                    g_hud.oem_last_icon_id = inst_on;
                    g_hud.icon_front = inst_on;
                    g_hud.icon_was_visible = 1;
                }
            }
            if (off_slot > 0 && off_slot < H_MAX) {
                g_hud.oem_child_write_ms[off_slot] = 0;
                g_hud.carplay_dirty[off_slot] = 0;
                g_hud.oem_hid_by_yield[off_slot] = 0;
                if (inst_on == 0 && inst_off == g_hud.icon_front) {
                    g_hud.icon_was_visible = 0;
                }
            }
            if (hud_oem_is_active() && (inst_on == g_hud.icon1_id || inst_on == g_hud.icon2_id)) {
                uint16_t sib = (inst_on == g_hud.icon1_id) ? g_hud.icon2_id : g_hud.icon1_id;
                int sib_slot = our_inst_slot(sib);
                if (sib != 0 && sib != inst_off && sib_slot > 0 && g_hud.carplay_dirty[sib_slot]) {
                    send_hud_set_vis(g_hud.dev, sib, 0);
                    send_hud_flush(g_hud.dev);
                    g_hud.carplay_dirty[sib_slot] = 0;
                    g_hud.oem_hid_by_yield[sib_slot] = 1;
                }
            }
            int touches_ours = ((off_slot > 0 && inst_off != g_hud.frame_id) ||
                                (on_slot > 0 && inst_on != g_hud.frame_id));
            if (!was_active && !hud_oem_is_active() && touches_ours) {
                uint16_t ack_inst = inst_off ? inst_off : inst_on;
                bridge_log("[HUD_OEM_CHILD_TOUCH] apnl6 func=0x020e off=0x%04x on=0x%04x -> waiting HW ack",
                           (unsigned)inst_off, (unsigned)inst_on);
                event_log("[HUD_OEM_CHILD_TOUCH] apnl6 func=0x020e off=0x%04x on=0x%04x -> waiting HW ack",
                          (unsigned)inst_off, (unsigned)inst_on);
                hud_wait_oem_ack_ex(tnow, HUD_FUNC_SWITCH_VISIBILITY, ack_inst, 1);
                g_hud.oem_wait_sw_zero_off = (inst_off == 0) ? 1u : 0u;
            }
        } else if (g_hud.open && ev->func_id == HUD_FUNC_SET_VISIBILITY) {
            int slot = our_inst_slot(ev->obj_inst);
            if (slot > 0 && slot < H_MAX) {
                if (ev->val != 0) {
                    g_hud.oem_child_write_ms[slot] = tnow;
                    g_hud.carplay_dirty[slot] = 0;
                    g_hud.oem_hid_by_yield[slot] = 0;
                    if (ev->obj_inst == g_hud.icon1_id || ev->obj_inst == g_hud.icon2_id) {
                        g_hud.oem_last_icon_id = ev->obj_inst;
                    }
                } else {
                    g_hud.oem_child_write_ms[slot] = 0;
                    g_hud.carplay_dirty[slot] = 0;
                }
            }
            if (!was_active && !hud_oem_is_active() && slot > 0 && ev->obj_inst != g_hud.frame_id) {
                bridge_log("[HUD_OEM_CHILD_TOUCH] apnl6 func=0x%04x inst=0x%04x vis=%u -> waiting HW ack",
                           (unsigned)ev->func_id, (unsigned)ev->obj_inst, (unsigned)ev->val);
                event_log("[HUD_OEM_CHILD_TOUCH] apnl6 func=0x%04x inst=0x%04x vis=%u -> waiting HW ack",
                          (unsigned)ev->func_id, (unsigned)ev->obj_inst, (unsigned)ev->val);
                hud_wait_oem_ack_ex(tnow, ev->func_id, ev->obj_inst, ev->val != 0 ? 1u : 0u);
            }
        }
    } else if (ev->kind == HUD_OEM_EV_HW_ACK) {
        if (g_hud.open && g_hud.oem_wait_ack && !hud_oem_is_active()) {
            uint64_t tnow = now_ms();
            hud_expire_stale_inflight(tnow);
            int direct_match = (ev->func_id == g_hud.oem_wait_func &&
                                (ev->obj_inst == 0 || ev->obj_inst == g_hud.oem_wait_inst));
            int self_flush_recent = (g_hud.inflight_flush > 0 && g_hud.inflight_flush_ts != 0 &&
                                     tnow >= g_hud.inflight_flush_ts &&
                                     (tnow - g_hud.inflight_flush_ts) < HUD_SHIM_SELF_FLUSH_GUARD_MS);
            int flush_match = (ev->func_id == HUD_FUNC_TERMINAL_INTERFACE &&
                               !self_flush_recent &&
                               hud_is_packetized_noack_func(g_hud.oem_wait_func));
            if (direct_match || flush_match) {
                hud_complete_oem_wait_ack(tnow, ev->func_id, ev->op_type,
                                          ev->obj_inst ? ev->obj_inst : g_hud.oem_wait_inst,
                                          "apnl6");
            }
        }
    } else if (ev->kind == HUD_OEM_EV_CREATE) {
        bridge_log("[HUD_OEM_CREATE] apnl6 0x0200 handle=0x%04x type=0x%02x",
                   (unsigned)ev->obj_inst, (unsigned)ev->val);
    }
}

static int bind_oem_obs_socket(void) {
    unlink(HUD_OEM_OBS_SOCK_PATH);
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    set_fd_cloexec_nonblock(fd, 1);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, HUD_OEM_OBS_SOCK_PATH, sizeof(addr.sun_path) - 1);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    chmod(HUD_OEM_OBS_SOCK_PATH, 0666);
    g_oem.obs_fd = fd;
    return fd;
}

static void close_oem_obs_socket(void) {
    if (g_oem.obs_fd >= 0) {
        close(g_oem.obs_fd);
        g_oem.obs_fd = -1;
        unlink(HUD_OEM_OBS_SOCK_PATH);
    }
}

static void oem_obs_drain(int vmost_fd) {
    if (g_oem.obs_fd < 0 || g_in_oem_drain) return;
    g_in_oem_drain = 1;
    HudOemEvent ev;
    for (int i = 0; i < 64; i++) {
        ssize_t n = recv(g_oem.obs_fd, &ev, sizeof(ev), MSG_DONTWAIT);
        if (n < (ssize_t)sizeof(ev)) break;
        hud_oem_handle_event(vmost_fd, &ev);
    }
    g_in_oem_drain = 0;
}

static int hud_bridge_ingest_rgd(RgdState *st, const uint8_t *buf, size_t len, uint64_t tnow) {
    if (!st) return 0;
    uint8_t prev_rs = st->route_state;
    if (!rgd_state_ingest(st, buf, len, tnow)) return 0;
    /* When route guidance restarts or finishes rerouting within the 2.5s debounce
     * window, the HUD session stays open and the first frame hash may match the
     * previous route; force a full restore + SetVisibility(frame_id, 1). */
    if (g_hud.open && prev_rs != st->route_state && (prev_rs == 0 || prev_rs == 3) &&
        (st->route_state == 1 || st->route_state == 2 || st->route_state == 5 || st->route_state == 6)) {
        g_hud.need_full_restore = 1;
    }
    return 1;
}

static uint64_t hud_bridge_tick_active(int vmost_fd, const HudRenderFrame *frame, int state_dirty, uint64_t tnow) {
    if (!g_hud.open || !frame || !frame->visible) return tnow;
    if (hud_oem_is_active()) return tnow;

    if (g_hud.oem_wait_ack) {
        if (tnow >= g_hud.oem_wait_deadline_ms) {
            bridge_log("[HUD_OEM_ACK_TIMEOUT] func=0x%04x inst=0x%04x -> fallback restore",
                       (unsigned)g_hud.oem_wait_func, (unsigned)g_hud.oem_wait_inst);
            event_log("[HUD_OEM_ACK_TIMEOUT] func=0x%04x inst=0x%04x -> fallback restore",
                      (unsigned)g_hud.oem_wait_func, (unsigned)g_hud.oem_wait_inst);
            g_hud.oem_wait_ack = 0;
            g_hud.oem_wait_long_coalesce = 0;
            g_hud.need_full_restore = 0;
            g_hud.restore_at_ms = 0;
            hud_session_render_frame(vmost_fd, frame, 1);
            tnow = now_ms();
        }
    } else if (g_hud.need_full_restore && g_hud.restore_at_ms != 0 && tnow < g_hud.restore_at_ms) {
        /* Still coalescing after OEM clear / child touch; do not bypass via last_hash == 0. */
    } else if (g_hud.last_hash == 0 || g_hud.need_full_restore) {
        g_hud.need_full_restore = 0;
        g_hud.restore_at_ms = 0;
        hud_session_render_frame(vmost_fd, frame, 1);
        tnow = now_ms();
    } else if (state_dirty || frame->content_hash != g_hud.last_hash) {
        hud_session_render_frame(vmost_fd, frame, 0);
        tnow = now_ms();
    }
    return tnow;
}

static int hud_config_load_readonly(const char *path) {
    hud_config_set_defaults(&g_cfg);
    int loaded = 0;
    if (path && path[0]) {
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            set_fd_cloexec_nonblock(fd, 0);
            char buf[1024];
            ssize_t n;
            do {
                n = read(fd, buf, sizeof(buf) - 1);
            } while (n < 0 && errno == EINTR);
            close(fd);
            if (n > 0) {
                buf[n] = '\0';
                loaded = hud_config_parse_text(&g_cfg, buf);
            }
        }
    }
    if (g_cfg_cli_ascii) g_cfg.force_ascii = 1;
    hud_config_sanitize(&g_cfg);
    g_force_ascii = g_cfg.force_ascii;
    return loaded;
}

static void hud_ctl_format_status(char *out, size_t cap, uint64_t tnow) {
    if (!out || cap == 0) return;
    int preview_sec = 0;
    if (g_preview_until_ms != 0 && tnow < g_preview_until_ms) {
        preview_sec = (int)((g_preview_until_ms - tnow + 999ULL) / 1000ULL);
    }
    uint16_t dev = g_hud.dev ? g_hud.dev : (g_discovered_hud_dev ? g_discovered_hud_dev : 0);
    int n = snprintf(out, cap,
                     "OK ver=%s enabled=%u hud_open=%d dev=0x%04x "
                     "oem_active=%d oem_seen=%d oem_rx=%u "
                     "rs=%u man_cnt=%u rx5201=%u rx5202=%u rx5204=%u "
                     "err_streak=%d preview=%d c01_ok=%d c01=0x%04x "
                     "show_lanes=%u show_street=%u show_distance=%u "
                     "oem_yield=%u force_ascii=%u layout_mode=%u "
                     "primary_color=%u dim_color=%u arc_poly_compat=%u\n",
                     HUD_BRIDGE_VERSION,
                     (unsigned)g_cfg.enabled,
                     g_hud.open ? 1 : 0,
                     (unsigned)dev,
                     hud_oem_is_active() ? 1 : 0,
                     g_oem.ever_seen ? 1 : 0,
                     (unsigned)g_oem.rx_events,
                     (unsigned)g_stat_rs,
                     (unsigned)g_stat_man_cnt,
                     (unsigned)g_stat_rx5201,
                     (unsigned)g_stat_rx5202,
                     (unsigned)g_stat_rx5204,
                     (int)g_hud_err_streak,
                     preview_sec,
                     g_hud_c01_valid ? 1 : 0,
                     (unsigned)g_hud_c01_mask,
                     (unsigned)g_cfg.show_lanes,
                     (unsigned)g_cfg.show_street,
                     (unsigned)g_cfg.show_distance,
                     (unsigned)g_cfg.oem_yield,
                     (unsigned)g_cfg.force_ascii,
                     (unsigned)g_cfg.layout_mode,
                     (unsigned)g_cfg.primary_color,
                     (unsigned)g_cfg.dim_color,
                     (unsigned)g_cfg.arc_poly_compat);
    if (n < 0) out[0] = '\0';
}

static void hud_ctl_reconcile_oem_yield_change(uint8_t prev_oem_yield) {
    if (prev_oem_yield == g_cfg.oem_yield) return;
    if (!g_cfg.oem_yield) {
        g_hud.oem_wait_ack = 0;
        g_hud.oem_wait_long_coalesce = 0;
        g_hud.oem_wait_sw_zero_off = 0;
        g_hud.oem_wait_deadline_ms = 0;
        g_hud.restore_at_ms = 0;
        g_hud.frame_hidden_for_oem = 0;
    } else if (g_hud.open && g_oem.active_count > 0) {
        for (int i = 0; i < g_oem.active_count; i++) {
            hud_oem_apply_yield_frame(g_vmost_fd, g_oem.active_insts[i], 0);
        }
    }
}

static void hud_ctl_mark_config_dirty(void) {
    g_force_ascii = g_cfg.force_ascii;
    if (g_hud.open) {
        g_hud.last_hash = 0;
        g_hud.last_icon_hash = 0;
        g_hud.last_lane_hash = 0;
        g_hud.need_full_restore = 1;
    }
}

static int hud_ctl_handle_line(const char *req, char *resp, size_t resp_cap, uint64_t tnow) {
    if (!req || !resp || resp_cap == 0) return -1;
    while (*req == ' ' || *req == '\t') req++;

    if (strncmp(req, "GET_STATUS", 10) == 0 &&
        (req[10] == '\0' || req[10] == '\n' || req[10] == '\r' || req[10] == ' ')) {
        hud_ctl_format_status(resp, resp_cap, tnow);
        return 0;
    }
    if (strncmp(req, "SET", 3) == 0 && (req[3] == ' ' || req[3] == '\t')) {
        const char *args = req + 4;
        uint8_t prev_oem_yield = g_cfg.oem_yield;
        int n_applied = hud_config_parse_text(&g_cfg, args);
        if (n_applied > 0) {
            hud_config_sanitize(&g_cfg);
            hud_ctl_mark_config_dirty();
            hud_ctl_reconcile_oem_yield_change(prev_oem_yield);
            bridge_log("[CTL] SET (%d keys): en=%u lanes=%u st=%u dist=%u yield=%u ascii=%u lay=%u pri=%u dim=%u arc=%u",
                       n_applied, (unsigned)g_cfg.enabled, (unsigned)g_cfg.show_lanes,
                       (unsigned)g_cfg.show_street, (unsigned)g_cfg.show_distance,
                       (unsigned)g_cfg.oem_yield, (unsigned)g_cfg.force_ascii,
                       (unsigned)g_cfg.layout_mode, (unsigned)g_cfg.primary_color,
                       (unsigned)g_cfg.dim_color, (unsigned)g_cfg.arc_poly_compat);
            event_log("[CTL] SET en=%u lanes=%u st=%u dist=%u yield=%u lay=%u pri=%u dim=%u",
                      (unsigned)g_cfg.enabled, (unsigned)g_cfg.show_lanes,
                      (unsigned)g_cfg.show_street, (unsigned)g_cfg.show_distance,
                      (unsigned)g_cfg.oem_yield, (unsigned)g_cfg.layout_mode,
                      (unsigned)g_cfg.primary_color, (unsigned)g_cfg.dim_color);
        }
        hud_ctl_format_status(resp, resp_cap, tnow);
        return 0;
    }
    if (strncmp(req, "PREVIEW_STOP", 12) == 0) {
        g_preview_until_ms = 0;
        hud_ctl_mark_config_dirty();
        hud_ctl_format_status(resp, resp_cap, tnow);
        return 0;
    }
    if (strncmp(req, "PREVIEW", 7) == 0 &&
        (req[7] == '\0' || req[7] == '\n' || req[7] == '\r' || req[7] == ' ')) {
        int sec = 5;
        if (req[7] == ' ') {
            long parsed = strtol(req + 8, NULL, 10);
            if (parsed >= 1 && parsed <= 15) sec = (int)parsed;
        }
        g_preview_until_ms = tnow + (uint64_t)sec * 1000ULL;
        g_factory_busy_until_ms = 0;
        hud_ctl_mark_config_dirty();
        bridge_log("[CTL] PREVIEW %ds (lay=%u pri=%u dim=%u)",
                   sec, (unsigned)g_cfg.layout_mode, (unsigned)g_cfg.primary_color,
                   (unsigned)g_cfg.dim_color);
        event_log("[CTL] PREVIEW %ds", sec);
        hud_ctl_format_status(resp, resp_cap, tnow);
        return 0;
    }
    if (strncmp(req, "RESET_HUD", 9) == 0) {
        g_ctl_reset_req = 1;
        g_factory_busy_until_ms = 0;
        bridge_log("[CTL] RESET_HUD requested");
        event_log("[CTL] RESET_HUD requested");
        hud_ctl_format_status(resp, resp_cap, tnow);
        return 0;
    }
    if (strncmp(req, "RESET_DEFAULTS", 14) == 0) {
        uint8_t prev_oem_yield = g_cfg.oem_yield;
        hud_config_set_defaults(&g_cfg);
        if (g_cfg_cli_ascii) g_cfg.force_ascii = 1;
        hud_ctl_mark_config_dirty();
        hud_ctl_reconcile_oem_yield_change(prev_oem_yield);
        bridge_log("[CTL] RESET_DEFAULTS");
        event_log("[CTL] RESET_DEFAULTS");
        hud_ctl_format_status(resp, resp_cap, tnow);
        return 0;
    }
    snprintf(resp, resp_cap, "ERR unknown_cmd\n");
    return -1;
}

static void bind_ctl_socket(void) {
    g_ctl_listen_fd = bind_unix_sock(HUD_CTL_SOCK_PATH, SOCK_STREAM, 1);
}

static void close_ctl_socket(void) {
    if (g_ctl_listen_fd >= 0) {
        close(g_ctl_listen_fd);
        g_ctl_listen_fd = -1;
        unlink(HUD_CTL_SOCK_PATH);
    }
}

static void ctl_accept_and_serve(uint64_t tnow) {
    if (g_ctl_listen_fd < 0) return;
    for (int i = 0; i < 8; i++) {
        int cfd = accept(g_ctl_listen_fd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) { i--; continue; }
            break;
        }
        set_fd_cloexec_nonblock(cfd, 1);

        char req[512];
        size_t used = 0;
        struct pollfd pfd;
        pfd.fd = cfd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        if (poll(&pfd, 1, 25) > 0 && (pfd.revents & POLLIN)) {
            while (used + 1 < sizeof(req)) {
                ssize_t n = recv(cfd, req + used, sizeof(req) - 1 - used, MSG_DONTWAIT);
                if (n <= 0) break;
                used += (size_t)n;
                if (memchr(req, '\n', used) != NULL) break;
            }
        }
        req[used] = '\0';
        if (used > 0) {
            char resp[768];
            hud_ctl_handle_line(req, resp, sizeof(resp), tnow);
            size_t rlen = strlen(resp);
            if (rlen > 0) {
                (void)send(cfd, resp, rlen, MSG_NOSIGNAL | MSG_DONTWAIT);
            }
        }
        close(cfd);
    }
}

static int hud_ctl_client_send(const char *sock_path, const char *cmd, char *out, size_t cap) {
    if (!sock_path || !sock_path[0] || !cmd || !cmd[0] || !out || cap < 2) return -1;
    out[0] = '\0';

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    set_fd_cloexec_nonblock(fd, 0);

    struct timeval tv;
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(sock_path) >= sizeof(addr.sun_path)) {
        close(fd);
        return -1;
    }
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }

    char wire[512];
    size_t clen = strlen(cmd);
    int has_nl = (clen > 0 && cmd[clen - 1] == '\n');
    int wlen = snprintf(wire, sizeof(wire), has_nl ? "%s" : "%s\n", cmd);
    if (wlen <= 0 || (size_t)wlen >= sizeof(wire)) {
        close(fd);
        return -1;
    }

    size_t sent = 0;
    while (sent < (size_t)wlen) {
        ssize_t n = send(fd, wire + sent, (size_t)wlen - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            close(fd);
            return -1;
        }
        sent += (size_t)n;
    }

    size_t got = 0;
    while (got + 1 < cap) {
        ssize_t n = recv(fd, out + got, cap - 1 - got, 0);
        if (n > 0) {
            got += (size_t)n;
            if (memchr(out, '\n', got) != NULL) break;
        } else if (n == 0) {
            break;
        } else {
            if (errno == EINTR) continue;
            break;
        }
    }
    out[got] = '\0';
    close(fd);
    return (got > 0) ? 0 : -1;
}

#ifndef HUD_BRIDGE_HOST_TEST
static void print_usage(const char *prog) {
    printf("Usage:\n"
           "  %s [--dev 0x0101] [--ascii] [--config /path/to/hud.conf]\n"
           "  %s --test-lanes [--dev 0x0101] [--ascii] [--config /path/to/hud.conf] [street_text]\n"
           "  %s --ctl <CMD> (e.g. GET_STATUS, \"PREVIEW 5\", RESET_HUD)\n",
           prog, prog, prog);
}

static int run_ctl_client(const char *cmd) {
    char resp[768];
    if (hud_ctl_client_send(HUD_CTL_SOCK_PATH, cmd, resp, sizeof(resp)) != 0) {
        fprintf(stderr, "hud_bridge --ctl failed: cannot reach %s (%s)\n",
                HUD_CTL_SOCK_PATH, strerror(errno));
        return 1;
    }
    size_t len = strlen(resp);
    if (len > 0) {
        fputs(resp, stdout);
        if (resp[len - 1] != '\n') fputc('\n', stdout);
    }
    return 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    signal(SIGSEGV, on_crash_sig);
    signal(SIGABRT, on_crash_sig);
    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_term_sig;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    uint16_t dev_override = 0;
    int test_lanes = 0;
    const char *test_street = "HUD 车道引导测试";
    const char *ctl_cmd = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dev") == 0 && i + 1 < argc) {
            dev_override = (uint16_t)strtoul(argv[++i], NULL, 16);
        } else if (strcmp(argv[i], "--ascii") == 0) {
            g_cfg_cli_ascii = 1;
            g_force_ascii = 1;
        } else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            g_config_path = argv[++i];
        } else if (strcmp(argv[i], "--ctl") == 0 && i + 1 < argc) {
            ctl_cmd = argv[++i];
        } else if (strcmp(argv[i], "--test-lanes") == 0) {
            test_lanes = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                test_street = argv[++i];
            }
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        }
    }

    if (ctl_cmd != NULL) {
        return run_ctl_client(ctl_cmd);
    }

    int cfg_loaded = hud_config_load_readonly(g_config_path);

    LogDefaultDomainSet("hud_bridge");
    LogSetDLTApplicationID("HUDB", "CarPlay HUD Bridge");

    int sock_fd = -1;
    if (!test_lanes) {
        bind_log_sockets();
        bind_oem_obs_socket();
        bind_ctl_socket();
        sock_fd = bind_rgd_socket();
        if (sock_fd < 0) {
            close_ctl_socket();
            close_oem_obs_socket();
            close_log_sockets();
            return 1;
        }
        bridge_log("Listening on %s (v=%s, cfg=%d en=%u lay=%u pri=%u dim=%u ascii=%d, oem_obs=%s, ctl=%s, log_stream=%s)",
                   CARPLAY_RGD_SOCK_PATH, HUD_BRIDGE_VERSION, cfg_loaded,
                   (unsigned)g_cfg.enabled, (unsigned)g_cfg.layout_mode,
                   (unsigned)g_cfg.primary_color, (unsigned)g_cfg.dim_color,
                   g_force_ascii,
                   (g_oem.obs_fd >= 0) ? HUD_OEM_OBS_SOCK_PATH : "off",
                   (g_ctl_listen_fd >= 0) ? HUD_CTL_SOCK_PATH : "off",
                   (g_log_stream_listen_fd >= 0) ? HUD_LOG_STREAM_SOCK_PATH : "off");
    }

    int rc = vmostConnect(on_most_msg, NULL, 0);
    if (rc != 0) {
        bridge_log("vmostConnect failed: %d (%s)", rc, vmostErrToString(rc));
        if (sock_fd >= 0) {
            close(sock_fd);
            unlink(CARPLAY_RGD_SOCK_PATH);
        }
        close_ctl_socket();
        close_oem_obs_socket();
        close_log_sockets();
        return 1;
    }
    vmostRegisterToEventsExt(on_net_event);
    int vmost_fd = -1;
    vmostFileDescriptorGet(&vmost_fd);
    g_vmost_fd = vmost_fd;
    bridge_log("Connected to vmostd: fd=%d", vmost_fd);
    if (test_lanes) {
        if (g_force_ascii && strcmp(test_street, "HUD 车道引导测试") == 0) {
            test_street = "Lane Test";
        }
        if (hud_session_open(vmost_fd, dev_override) == 0) {
            HudRenderFrame frame;
            hud_render_build_test_frame_ex(g_icon_w, g_icon_h, g_lane_w, g_lane_h, test_street, &g_cfg, &frame);
            bridge_log("Drawing test-lanes frame: icon_polys=%u lane_polys=%u street='%s'",
                       (unsigned)frame.icon_poly_count, (unsigned)frame.lane_poly_count, frame.street_text);
            hud_session_render_frame(vmost_fd, &frame, 1);
            pump_until(vmost_fd, 8000, NULL);
            hud_session_close(vmost_fd);
        }
        vmostDisconnect();
        return 0;
    }

    RgdState st;
    rgd_state_init(&st);
    uint64_t next_retry_ms = 0;
    uint64_t last_rgd_log_ms = 0;
    uint32_t rx5201_cnt = 0, rx5202_cnt = 0, rx5204_cnt = 0;
    uint8_t  prev_log_rs = 0xFF, prev_log_supp = 0xFF, prev_log_lane_show = 0xFF;
    uint16_t prev_log_man_idx = 0xFFFF;
    uint32_t prev_log_5204 = 0;
    uint8_t  prev_ev_rs = 0xFF, prev_ev_type = 0xFF, prev_ev_lane = 0xFF;
    uint16_t prev_ev_man_idx = 0xFFFF;
    char     prev_ev_street[HUD_STR_MAX] = { 0 };

    int unexpected_exit = 0;
    while (g_running) {
        struct pollfd pfds[6];
        nfds_t nfds = 0;
        int idx_rgd = -1, idx_vmost = -1, idx_oem = -1, idx_ctl = -1, idx_log_srv = -1, idx_log_in = -1;

        idx_rgd = (int)nfds;
        pfds[nfds].fd = sock_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;

        if (vmost_fd >= 0) {
            idx_vmost = (int)nfds;
            pfds[nfds].fd = vmost_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }
        if (g_oem.obs_fd >= 0) {
            idx_oem = (int)nfds;
            pfds[nfds].fd = g_oem.obs_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }
        if (g_ctl_listen_fd >= 0) {
            idx_ctl = (int)nfds;
            pfds[nfds].fd = g_ctl_listen_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }
        if (g_log_stream_listen_fd >= 0) {
            idx_log_srv = (int)nfds;
            pfds[nfds].fd = g_log_stream_listen_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }
        if (g_log_ingest_fd >= 0) {
            idx_log_in = (int)nfds;
            pfds[nfds].fd = g_log_ingest_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }

        g_stage = "main_poll";
        int poll_ms = (g_hud.open && !hud_oem_is_active() &&
                       (g_hud.oem_wait_ack || g_hud.restore_at_ms != 0)) ? 20 : 100;
        int prc = poll(pfds, nfds, poll_ms);
        if (prc < 0 && errno != EINTR) {
            unexpected_exit = 1;
            break;
        }

        if (prc > 0 && idx_log_srv >= 0 && (pfds[idx_log_srv].revents & POLLIN)) {
            log_stream_accept_clients();
        }
        if (prc > 0 && idx_log_in >= 0 && (pfds[idx_log_in].revents & POLLIN)) {
            log_ingest_drain();
        }
        if (prc > 0 && idx_oem >= 0 && (pfds[idx_oem].revents & POLLIN)) {
            oem_obs_drain(vmost_fd);
        }

        uint64_t tnow = now_ms();
        if (prc > 0 && idx_ctl >= 0 && (pfds[idx_ctl].revents & POLLIN)) {
            ctl_accept_and_serve(tnow);
        }
        int state_dirty = 0;

        if (prc > 0 && idx_rgd >= 0 && (pfds[idx_rgd].revents & POLLIN)) {
            uint8_t buf[4096];
            for (int burst = 0; burst < 32; burst++) {
                ssize_t n = recv(sock_fd, buf, sizeof(buf), MSG_DONTWAIT);
                if (n <= 0) break;
                if (n >= 6 && buf[0] == 0x40 && buf[1] == 0x40) {
                    uint16_t mid = ((uint16_t)buf[4] << 8) | buf[5];
                    if (mid == IAP2_MSG_ROUTE_GUIDANCE_UPDATE) rx5201_cnt++;
                    else if (mid == IAP2_MSG_ROUTE_GUIDANCE_MANEUVER) rx5202_cnt++;
                    else if (mid == IAP2_MSG_LANE_GUIDANCE_INFO) rx5204_cnt++;
                }
                if (hud_bridge_ingest_rgd(&st, buf, (size_t)n, tnow)) {
                    state_dirty = 1;
                }
            }
        }
        g_stat_rs = st.route_state;
        g_stat_man_cnt = st.man_count;
        g_stat_rx5201 = rx5201_cnt;
        g_stat_rx5202 = rx5202_cnt;
        g_stat_rx5204 = rx5204_cnt;
        if (st.source_name[0] != '\0') {
            snprintf(g_stat_source, sizeof(g_stat_source), "%s", st.source_name);
        }

        if (state_dirty) {
            int changed = (st.route_state != prev_log_rs ||
                           st.source_supports_rg != prev_log_supp ||
                           st.man_current_idx != prev_log_man_idx ||
                           st.lane_guidance_showing != prev_log_lane_show ||
                           (rx5204_cnt != prev_log_5204 && (prev_log_5204 == 0 || rx5204_cnt - prev_log_5204 >= 10)));
            if (changed || (tnow - last_rgd_log_ms) >= 60000ULL) {
                bridge_log("[RGD] rs=%u supp=%u(%u) man=%u/%u lane=%u(idx=%u,has=%u) dist=%u rx=(%u,%u,%u)",
                           (unsigned)st.route_state, (unsigned)st.source_supports_rg,
                           (unsigned)st.has_source_supports_rg,
                           (unsigned)st.man_current_idx, (unsigned)st.man_count,
                           (unsigned)st.lane_guidance_showing, (unsigned)st.lane_guidance_idx,
                           (unsigned)st.has_lane_idx, (unsigned)st.dist_maneuver_m,
                           (unsigned)rx5201_cnt, (unsigned)rx5202_cnt, (unsigned)rx5204_cnt);
                prev_log_rs = st.route_state;
                prev_log_supp = st.source_supports_rg;
                prev_log_man_idx = st.man_current_idx;
                prev_log_lane_show = st.lane_guidance_showing;
                prev_log_5204 = rx5204_cnt;
                last_rgd_log_ms = tnow;
            }
        }

        if (idx_vmost >= 0 && prc > 0 && (pfds[idx_vmost].revents & (POLLIN | POLLERR | POLLHUP))) {
            short rev = pfds[idx_vmost].revents;
            if ((rev & (POLLERR | POLLHUP)) && !(rev & POLLIN)) {
                bridge_log("vmost fd hung up (revents=0x%x); closing HUD session", (unsigned)rev);
                hud_session_close(vmost_fd);
                unexpected_exit = 1;
                break;
            }
            if (vmostProcessMessages() != 0) {
                bridge_log("vmostProcessMessages error; closing HUD session");
                hud_session_close(vmost_fd);
                unexpected_exit = 1;
                break;
            }
            tnow = now_ms();
        }

        if (g_ctl_reset_req) {
            g_ctl_reset_req = 0;
            next_retry_ms = 0;
            g_factory_busy_until_ms = 0;
            g_hud_error_seen = 0;
            g_oem.active_count = 0;
            hud_oem_clear_yield_tracking();
            if (g_hud.open) {
                hud_session_close(vmost_fd);
            }
        }

        if (g_hud_error_seen && g_hud.open) {
            bridge_log("HUD ErrorAck seen; yielding 5s in case factory nav took 0x82/0x00");
            g_hud_error_seen = 0;
            g_factory_busy_until_ms = tnow + 5000ULL;
            hud_session_close(vmost_fd);
        }

        int preview_active = (g_preview_until_ms != 0 && tnow < g_preview_until_ms);
        if (g_preview_was_active && !preview_active) {
            g_preview_until_ms = 0;
            g_preview_was_active = 0;
            hud_ctl_mark_config_dirty();
        }

        int nav_should_show = g_cfg.enabled && rgd_state_should_show(&st, tnow);
        int should_show = preview_active || nav_should_show;
        if (should_show && tnow < g_factory_busy_until_ms) {
            should_show = 0;
        }

        if (should_show) {
            if (!g_hud.open && !hud_oem_is_active() && tnow >= next_retry_ms) {
                if (hud_session_open(vmost_fd, dev_override) != 0) {
                    next_retry_ms = tnow + 3000ULL;
                }
            }
            if (g_hud.open) {
                HudRenderFrame frame;
                if (preview_active) {
                    const char *pstreet = g_cfg.force_ascii ? "HUD Preview" : "CarPlay HUD 预览";
                    hud_render_build_test_frame_ex(g_icon_w, g_icon_h, g_lane_w, g_lane_h,
                                                   pstreet, &g_cfg, &frame);
                    g_preview_was_active = 1;
                    if (frame.visible) {
                        tnow = hud_bridge_tick_active(vmost_fd, &frame, 0, tnow);
                    }
                } else {
                    hud_render_build_frame_ex(&st, tnow, g_icon_w, g_icon_h, g_lane_w, g_lane_h, &g_cfg, &frame);
                    if (frame.visible) {
                        if (st.route_state != prev_ev_rs || st.man_current_idx != prev_ev_man_idx ||
                            frame.man_type != prev_ev_type || frame.lane_visible != prev_ev_lane ||
                            strcmp(frame.street_text, prev_ev_street) != 0) {
                            event_log("FRAME rs=%u man=%u/%u type=%u ang=%d lane=%u(%u) dist='%s%s' street='%s' (len=%zu)",
                                      (unsigned)st.route_state, (unsigned)st.man_current_idx, (unsigned)st.man_count,
                                      (unsigned)frame.man_type, (int)frame.exit_angle,
                                      (unsigned)frame.lane_visible, (unsigned)frame.icon_poly_count,
                                      frame.dist_text, frame.unit_text, frame.street_text, strlen(frame.street_text));
                            prev_ev_rs = st.route_state;
                            prev_ev_man_idx = st.man_current_idx;
                            prev_ev_type = frame.man_type;
                            prev_ev_lane = frame.lane_visible;
                            snprintf(prev_ev_street, sizeof(prev_ev_street), "%s", frame.street_text);
                        }
                        tnow = hud_bridge_tick_active(vmost_fd, &frame, state_dirty, tnow);
                    }
                }
            }
        } else if (g_hud.open) {
            bridge_log("Guidance inactive (enabled=%u route_state=%u stopped=%u rx=(%u,%u,%u)); releasing HUD",
                       (unsigned)g_cfg.enabled, (unsigned)st.route_state, (unsigned)st.stopped_explicit,
                       (unsigned)rx5201_cnt, (unsigned)rx5202_cnt, (unsigned)rx5204_cnt);
            event_log("Guidance inactive (enabled=%u route_state=%u stopped=%u rx=(%u,%u,%u)); releasing HUD",
                      (unsigned)g_cfg.enabled, (unsigned)st.route_state, (unsigned)st.stopped_explicit,
                      (unsigned)rx5201_cnt, (unsigned)rx5202_cnt, (unsigned)rx5204_cnt);
            hud_session_close(vmost_fd);
        }
        log_ingest_drain();
        log_stream_accept_clients();
    }

    bridge_log("Shutting down hud_bridge (sig=%d unexpected=%d)...", (int)g_term_sig, unexpected_exit);
    hud_session_close(vmost_fd);
    vmostDisconnect();
    close(sock_fd);
    unlink(CARPLAY_RGD_SOCK_PATH);
    close_ctl_socket();
    close_oem_obs_socket();
    close_log_sockets();
    return unexpected_exit ? 1 : 0;
}
#endif /* HUD_BRIDGE_HOST_TEST */
