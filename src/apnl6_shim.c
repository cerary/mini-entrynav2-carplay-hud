/*
 * apnl6_shim.c - Event-driven LD_PRELOAD observer & state-preserving proxy
 *                for EntryNav2 Asia nav (apnl6).
 *
 * Why a state-preserving proxy is required (verified by apnnavc disassembly):
 *   1. apnnavc caches per-instance draw attributes (LineColor 0x0218,
 *      LineWidth 0x0219, FillMode 0x021C, FillColor 0x021B) in RAM
 *      (GudingIcon1/2_*, reset only at HUD startup) and skips emitting
 *      attributes that match its cache. When CarPlay draws white (0x04)
 *      arrows into shared 1/2.GuidingIcon (0x0005/0x0006), apnnavc's next
 *      orange (0x0B) speed-camera frame skips 0x0218/0x021B and renders white.
 *   2. apnnavc tracks its double-buffer GuidingIcon/LaneGuidance front instance
 *      and skips redrawing identical consecutive alerts (assuming the previous
 *      icon still lives in HUD VRAM), while CarPlay has overwritten or flipped
 *      the shared buffers (or hidden text widgets when show_street/show_distance=0).
 *   3. All apnnavc -> HUD 0x82/0x00 commands pass through apnl6's
 *      vmostMostMsgSend() into its MHP packetizer (reserved_14=2) before
 *      vmostMostPacketizerFlush(). Injecting OpType=0x00/0x08 PACK commands
 *      inside vmostMostMsgSend() adds zero extra flushes, zero extra 0x0D
 *      ACKs, zero cross-process races, and is 100% pure event-driven.
 *
 * No files are opened or written on the head unit. No threads are spawned.
 * No dynamic heap allocation is used. Stack footprint stays < 512 bytes.
 */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "hud_oem_obs.h"
#include "vmost_api.h"

#define HUD_LOG_INGEST_SOCK_PATH "/tmp/hud_log_ingest.sock"
#define MAX_TRACKED_FRAMES       32
#define MAX_PENDING_HANDLES      32
#define MAX_TRACKED_ATTRS        16
#define MAX_SNAP_CMDS            48
#define MAX_SNAP_PAYLOAD         256   /* max OEM polygon observed: 45 pts = 186 bytes */
#define MAX_SNAP_TOTAL_BYTES     2048  /* keep replayed snapshot comfortably within MHP packetizer cap */

#define ATTR_BIT_LC  0x01u
#define ATTR_BIT_LW  0x02u
#define ATTR_BIT_FM  0x04u
#define ATTR_BIT_FC  0x08u
#define ATTR_BIT_ALL 0x0Fu

#define TOUCH_STREET     0x01u
#define TOUCH_DIST       0x02u
#define TOUCH_UNIT       0x04u
#define TOUCH_LANE1      0x08u
#define TOUCH_LANE2      0x10u
#define TOUCH_ICON_DRAWN 0x20u

typedef enum {
    ROLE_NONE = 0,
    ROLE_TOPFRAME,
    ROLE_OTHER_FRAME,
    ROLE_STREET,
    ROLE_DIST,
    ROLE_UNIT,
    ROLE_ICON1,
    ROLE_ICON2,
    ROLE_LANE1,
    ROLE_LANE2
} ShimRole;

typedef struct {
    uint16_t handle;
    uint8_t  role;
} PendingHandle;

typedef struct {
    uint16_t inst_id;
    uint8_t  valid_mask;
    uint8_t  needs_sync;
    uint8_t  line_color;
    uint8_t  line_width;
    uint8_t  fill_mode;
    uint8_t  fill_color;
} OemAttrCache;

typedef struct {
    uint16_t func_id;
    uint32_t op_type;
    uint16_t data_len;
    uint8_t  data[MAX_SNAP_PAYLOAD];
} SnapCmd;

typedef struct {
    uint8_t  active;
    uint8_t  valid;
    uint8_t  has_draw;
    uint8_t  overflow;
    uint16_t inst_id;
    uint16_t count;
    uint32_t total_bytes;
    SnapCmd  cmds[MAX_SNAP_CMDS];
} IconSnapshot;

typedef int (*vmost_send_fn)(VMost_Msg_t *msg);
typedef int (*vmost_connect_fn)(VMost_MsgReceivedCb msg_cb, void *user_data, uint8_t use_glib_mainloop);
typedef int (*vmost_flush_fn)(uint16_t tgt_addr, uint8_t fblock_id, uint8_t inst_id, uint16_t func_id, uint32_t op_type);

static volatile int g_is_apnl6 = 0;
static pthread_once_t g_init_once = PTHREAD_ONCE_INIT;
static vmost_send_fn g_real_send = NULL;
static vmost_connect_fn g_real_connect = NULL;
static vmost_flush_fn g_real_flush = NULL;
static VMost_MsgReceivedCb g_real_msg_cb = NULL;
static void *g_real_user_data = NULL;
static int g_obs_fd = -1;
static struct sockaddr_un g_obs_addr;
static struct sockaddr_un g_log_addr;

static pthread_mutex_t g_track_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_replay_mu = PTHREAD_MUTEX_INITIALIZER;
static PendingHandle g_pending_handles[MAX_PENDING_HANDLES];
static int g_pending_handle_count = 0;
static uint16_t g_frame_insts[MAX_TRACKED_FRAMES];
static int g_frame_inst_count = 0;
static uint16_t g_last_draw_inst = 0;
static uint8_t  g_pending_flush_acks = 0;

/* Learned shared TopFrame widget InstanceIDs (zero hardcoding). */
static uint16_t g_topframe_inst = 0;
static uint16_t g_street_inst   = 0;
static uint16_t g_dist_inst     = 0;
static uint16_t g_unit_inst     = 0;
static uint16_t g_icon1_inst    = 0;
static uint16_t g_icon2_inst    = 0;
static uint16_t g_lane1_inst    = 0;
static uint16_t g_lane2_inst    = 0;

/* Per-instance OEM draw attribute mirror + GuidingIcon snapshot/visibility tracker. */
static OemAttrCache g_attrs[MAX_TRACKED_ATTRS];
static int g_attr_count = 0;
static IconSnapshot g_rec;
static IconSnapshot g_snap;
static IconSnapshot g_replay_buf; /* static BSS copy for unlocked replay (small thread stack safe) */
static uint16_t g_oem_icon_front = 0;
static uint16_t g_alert_drawn_icon_inst = 0;
static uint8_t  g_oem_icon_wanted = 0;
static uint8_t  g_icon_explicit_hide_mask = 0;
static uint8_t  g_topframe_oem_active = 0;
static uint8_t  g_alert_touched_mask = 0;
static uint8_t  g_shim_hid_mask = 0;

static void send_dgram(const struct sockaddr_un *dst, const void *buf, size_t len) {
#ifdef APNL6_SHIM_HOST_TEST
    extern void apnl6_test_on_dgram(const struct sockaddr_un *dst, const void *buf, size_t len);
    apnl6_test_on_dgram(dst, buf, len);
#else
    if (g_obs_fd < 0 || !dst || !buf || len == 0) return;
    (void)sendto(g_obs_fd, buf, len, MSG_DONTWAIT | MSG_NOSIGNAL,
                 (const struct sockaddr *)dst, sizeof(*dst));
#endif
}

static void shim_log_line(const char *line) {
    if (!line || !line[0]) return;
    send_dgram(&g_log_addr, line, strlen(line));
}

static uint16_t rd_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static void wr_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)((v >> 8) & 0xFFu);
    p[1] = (uint8_t)(v & 0xFFu);
}

static int send_injected_u16_u8(uint16_t dev_addr, uint32_t pkt_mode,
                                uint16_t func_id, uint32_t op_type,
                                uint16_t inst_id, uint8_t val) {
    if (!g_real_send || inst_id == 0) return -1;
    uint8_t buf[3];
    wr_be16(buf, inst_id);
    buf[2] = val;
    VMost_Msg_t m;
    memset(&m, 0, sizeof(m));
    m.dev_addr    = dev_addr;
    m.fblock_id   = HUD_FBLOCK_ID;
    m.inst_id     = HUD_INST_ID;
    m.func_id     = func_id;
    m.op_type     = op_type;
    m.data_len    = 3;
    m.data        = buf;
    m.reserved_14 = pkt_mode;
    return g_real_send(&m);
}

static int send_injected_u16(uint16_t dev_addr, uint32_t pkt_mode,
                             uint16_t func_id, uint32_t op_type,
                             uint16_t inst_id) {
    if (!g_real_send || inst_id == 0) return -1;
    uint8_t buf[2];
    wr_be16(buf, inst_id);
    VMost_Msg_t m;
    memset(&m, 0, sizeof(m));
    m.dev_addr    = dev_addr;
    m.fblock_id   = HUD_FBLOCK_ID;
    m.inst_id     = HUD_INST_ID;
    m.func_id     = func_id;
    m.op_type     = op_type;
    m.data_len    = 2;
    m.data        = buf;
    m.reserved_14 = pkt_mode;
    return g_real_send(&m);
}

static int send_injected_raw(uint16_t dev_addr, uint32_t pkt_mode,
                             uint16_t func_id, uint32_t op_type,
                             const uint8_t *data, uint16_t data_len) {
    if (!g_real_send || !data || data_len == 0) return -1;
    uint8_t copy[MAX_SNAP_PAYLOAD];
    if (data_len > sizeof(copy)) return -1;
    memcpy(copy, data, data_len);
    VMost_Msg_t m;
    memset(&m, 0, sizeof(m));
    m.dev_addr    = dev_addr;
    m.fblock_id   = HUD_FBLOCK_ID;
    m.inst_id     = HUD_INST_ID;
    m.func_id     = func_id;
    m.op_type     = op_type;
    m.data_len    = data_len;
    m.data        = copy;
    m.reserved_14 = pkt_mode;
    return g_real_send(&m);
}

/* Decode ASCII (enc=0x01) or UTF-16BE (enc=0x00) MOSTString into clean ASCII buffer. */
static size_t decode_most_ascii(const uint8_t *p, uint16_t len, char *out, size_t cap) {
    if (!p || len < 2 || !out || cap < 2) return 0;
    size_t n = 0;
    if (p[0] == 0x01) {
        for (uint16_t i = 1; i < len && n + 1 < cap; i++) {
            if (p[i] == 0) break;
            out[n++] = (char)p[i];
        }
    } else if (p[0] == 0x00) {
        for (uint16_t i = 1; (uint16_t)(i + 1) < len && n + 1 < cap; i = (uint16_t)(i + 2)) {
            uint16_t ch = rd_be16(p + i);
            if (ch == 0) break;
            out[n++] = (ch < 0x80u) ? (char)ch : '?';
        }
    } else {
        return 0;
    }
    out[n] = '\0';
    return n;
}

static int most_text_is_nonempty(const uint8_t *p, uint16_t len) {
    if (!p || len < 2) return 0;
    if (p[0] == 0x01) {
        return p[1] != 0;
    }
    if (p[0] == 0x00) {
        return len >= 3 && (p[1] != 0 || p[2] != 0);
    }
    return 1;
}

static ShimRole classify_widget_name(const char *name, int is_frame_type) {
    if (!name || !name[0]) return is_frame_type ? ROLE_OTHER_FRAME : ROLE_NONE;
    if (strcmp(name, "TopFrame") == 0)       return ROLE_TOPFRAME;
    if (strncmp(name, "TopFrame", 8) == 0)   return ROLE_OTHER_FRAME;
    if (is_frame_type)                       return ROLE_OTHER_FRAME;
    if (strcmp(name, "ComingStreet") == 0)   return ROLE_STREET;
    if (strcmp(name, "Distance") == 0)       return ROLE_DIST;
    if (strcmp(name, "Unit") == 0)           return ROLE_UNIT;
    if (strcmp(name, "1.GuidingIcon") == 0)  return ROLE_ICON1;
    if (strcmp(name, "2.GuidingIcon") == 0)  return ROLE_ICON2;
    if (strcmp(name, "1.LaneGuidance") == 0) return ROLE_LANE1;
    if (strcmp(name, "2.LaneGuidance") == 0) return ROLE_LANE2;
    return ROLE_NONE;
}

static void track_set_handle_role(uint16_t handle, ShimRole role) {
    pthread_mutex_lock(&g_track_mu);
    for (int i = 0; i < g_pending_handle_count; i++) {
        if (g_pending_handles[i].handle == handle) {
            if (role == ROLE_NONE) {
                g_pending_handles[i] = g_pending_handles[g_pending_handle_count - 1];
                g_pending_handle_count--;
            } else {
                g_pending_handles[i].role = (uint8_t)role;
            }
            pthread_mutex_unlock(&g_track_mu);
            return;
        }
    }
    if (role != ROLE_NONE) {
        if (g_pending_handle_count >= MAX_PENDING_HANDLES) {
            memmove(&g_pending_handles[0], &g_pending_handles[1],
                    (size_t)(MAX_PENDING_HANDLES - 1) * sizeof(g_pending_handles[0]));
            g_pending_handle_count = MAX_PENDING_HANDLES - 1;
        }
        g_pending_handles[g_pending_handle_count].handle = handle;
        g_pending_handles[g_pending_handle_count].role   = (uint8_t)role;
        g_pending_handle_count++;
    }
    pthread_mutex_unlock(&g_track_mu);
}

static ShimRole track_consume_handle_role(uint16_t handle) {
    ShimRole role = ROLE_NONE;
    pthread_mutex_lock(&g_track_mu);
    for (int i = 0; i < g_pending_handle_count; i++) {
        if (g_pending_handles[i].handle == handle) {
            role = (ShimRole)g_pending_handles[i].role;
            g_pending_handles[i] = g_pending_handles[g_pending_handle_count - 1];
            g_pending_handle_count--;
            break;
        }
    }
    pthread_mutex_unlock(&g_track_mu);
    return role;
}

static void track_add_frame_locked(uint16_t inst) {
    if (inst == 0) return;
    for (int i = 0; i < g_frame_inst_count; i++) {
        if (g_frame_insts[i] == inst) return;
    }
    if (g_frame_inst_count >= MAX_TRACKED_FRAMES) {
        memmove(&g_frame_insts[0], &g_frame_insts[1],
                (size_t)(MAX_TRACKED_FRAMES - 1) * sizeof(g_frame_insts[0]));
        g_frame_inst_count = MAX_TRACKED_FRAMES - 1;
    }
    g_frame_insts[g_frame_inst_count++] = inst;
}

static void track_remove_frame_locked(uint16_t inst) {
    for (int i = 0; i < g_frame_inst_count; i++) {
        if (g_frame_insts[i] == inst) {
            g_frame_insts[i] = g_frame_insts[g_frame_inst_count - 1];
            g_frame_inst_count--;
            break;
        }
    }
}

static int track_is_frame_locked(uint16_t inst) {
    for (int i = 0; i < g_frame_inst_count; i++) {
        if (g_frame_insts[i] == inst) return 1;
    }
    return 0;
}

static int is_shared_icon_locked(uint16_t inst) {
    return inst != 0 && (inst == g_icon1_inst || inst == g_icon2_inst);
}

static uint16_t other_icon_locked(uint16_t inst) {
    if (inst == 0) return 0;
    if (inst == g_icon1_inst) return g_icon2_inst;
    if (inst == g_icon2_inst) return g_icon1_inst;
    return 0;
}

static int is_shared_lane_locked(uint16_t inst) {
    return inst != 0 && (inst == g_lane1_inst || inst == g_lane2_inst);
}

static uint16_t other_lane_locked(uint16_t inst) {
    if (inst == 0) return 0;
    if (inst == g_lane1_inst) return g_lane2_inst;
    if (inst == g_lane2_inst) return g_lane1_inst;
    return 0;
}

static OemAttrCache *attr_get_or_create_locked(uint16_t inst_id) {
    if (inst_id == 0) return NULL;
    for (int i = 0; i < g_attr_count; i++) {
        if (g_attrs[i].inst_id == inst_id) return &g_attrs[i];
    }
    if (g_attr_count < MAX_TRACKED_ATTRS) {
        OemAttrCache *a = &g_attrs[g_attr_count++];
        memset(a, 0, sizeof(*a));
        a->inst_id = inst_id;
        return a;
    }
    memmove(&g_attrs[0], &g_attrs[1], (size_t)(MAX_TRACKED_ATTRS - 1) * sizeof(g_attrs[0]));
    OemAttrCache *a = &g_attrs[MAX_TRACKED_ATTRS - 1];
    memset(a, 0, sizeof(*a));
    a->inst_id = inst_id;
    return a;
}

static OemAttrCache *attr_find_locked(uint16_t inst_id) {
    if (inst_id == 0) return NULL;
    for (int i = 0; i < g_attr_count; i++) {
        if (g_attrs[i].inst_id == inst_id) return &g_attrs[i];
    }
    return NULL;
}

static void attr_forget_locked(uint16_t inst_id) {
    for (int i = 0; i < g_attr_count; i++) {
        if (g_attrs[i].inst_id == inst_id) {
            g_attrs[i] = g_attrs[g_attr_count - 1];
            g_attr_count--;
            break;
        }
    }
}

static void rec_append_locked(uint16_t func_id, uint32_t op_type, const uint8_t *data, uint16_t len) {
    if (!g_rec.active || g_rec.overflow) return;
    if (g_rec.count >= MAX_SNAP_CMDS || len > MAX_SNAP_PAYLOAD || !data || len == 0 ||
        (g_rec.total_bytes + (uint32_t)len) > MAX_SNAP_TOTAL_BYTES) {
        g_rec.overflow = 1;
        return;
    }
    SnapCmd *c = &g_rec.cmds[g_rec.count++];
    c->func_id  = func_id;
    c->op_type  = op_type;
    c->data_len = len;
    memcpy(c->data, data, len);
    g_rec.total_bytes += (uint32_t)len;
}

static void rec_append_u16_u8_locked(uint16_t func_id, uint32_t op_type, uint16_t inst_id, uint8_t val) {
    uint8_t buf[3];
    wr_be16(buf, inst_id);
    buf[2] = val;
    rec_append_locked(func_id, op_type, buf, 3);
}

static void rec_commit_locked(void) {
    if (!g_rec.active) return;
    if (g_rec.has_draw && !g_rec.overflow && g_rec.count > 0 && g_rec.inst_id != 0) {
        g_snap = g_rec;
        g_snap.active = 0;
        g_snap.valid  = 1;
    }
    g_rec.active = 0;
}

static void clear_topframe_alert_state_locked(void) {
    if (!g_topframe_oem_active) return;
    g_topframe_oem_active = 0;
    g_alert_touched_mask = 0;
    g_shim_hid_mask = 0;
    g_icon_explicit_hide_mask = 0;
    g_alert_drawn_icon_inst = 0;
    g_rec.active = 0;
}

static void bind_learned_role_locked(ShimRole role, uint16_t inst_id) {
    if (inst_id == 0) return;
    switch (role) {
    case ROLE_TOPFRAME:
        g_topframe_inst = inst_id;
        track_add_frame_locked(inst_id);
        break;
    case ROLE_OTHER_FRAME:
        track_add_frame_locked(inst_id);
        break;
    case ROLE_STREET: g_street_inst = inst_id; break;
    case ROLE_DIST:   g_dist_inst   = inst_id; break;
    case ROLE_UNIT:   g_unit_inst   = inst_id; break;
    case ROLE_ICON1:  g_icon1_inst  = inst_id; break;
    case ROLE_ICON2:  g_icon2_inst  = inst_id; break;
    case ROLE_LANE1:  g_lane1_inst  = inst_id; break;
    case ROLE_LANE2:  g_lane2_inst  = inst_id; break;
    default: break;
    }
}

static void release_learned_inst_locked(uint16_t inst_id) {
    track_remove_frame_locked(inst_id);
    attr_forget_locked(inst_id);
    if (inst_id == g_topframe_inst) {
        g_topframe_inst = 0;
        g_topframe_oem_active = 0;
        g_alert_touched_mask = 0;
        g_shim_hid_mask = 0;
        g_icon_explicit_hide_mask = 0;
        g_alert_drawn_icon_inst = 0;
        g_rec.active = 0;
    }
    if (inst_id == g_street_inst) g_street_inst = 0;
    if (inst_id == g_dist_inst)   g_dist_inst   = 0;
    if (inst_id == g_unit_inst)   g_unit_inst   = 0;
    if (inst_id == g_icon1_inst)  g_icon1_inst  = 0;
    if (inst_id == g_icon2_inst)  g_icon2_inst  = 0;
    if (inst_id == g_lane1_inst)  g_lane1_inst  = 0;
    if (inst_id == g_lane2_inst)  g_lane2_inst  = 0;
    if (inst_id == g_oem_icon_front) g_oem_icon_front = 0;
    if (inst_id == g_alert_drawn_icon_inst) g_alert_drawn_icon_inst = 0;
    if (inst_id == g_rec.inst_id) g_rec.active = 0;
    if (inst_id == g_snap.inst_id) g_snap.valid = 0;
}

static uint8_t widget_touch_bit_locked(uint16_t inst_id) {
    if (inst_id == 0) return 0;
    if (inst_id == g_street_inst) return TOUCH_STREET;
    if (inst_id == g_dist_inst)   return TOUCH_DIST;
    if (inst_id == g_unit_inst)   return TOUCH_UNIT;
    if (inst_id == g_lane1_inst)  return TOUCH_LANE1;
    if (inst_id == g_lane2_inst)  return TOUCH_LANE2;
    return 0;
}

static int is_apnl6_process(void) {
#ifdef APNL6_SHIM_HOST_TEST
    return 1;
#else
    char exe[256];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) return 0;
    exe[n] = '\0';
    const char *slash = strrchr(exe, '/');
    const char *base = slash ? (slash + 1) : exe;
    return strcmp(base, "apnl6") == 0;
#endif
}

static void do_init(void) {
#ifdef APNL6_SHIM_HOST_TEST
    g_is_apnl6 = 1;
#else
    g_is_apnl6 = is_apnl6_process();
    g_real_send = (vmost_send_fn)dlsym(RTLD_NEXT, "vmostMostMsgSend");
    g_real_connect = (vmost_connect_fn)dlsym(RTLD_NEXT, "vmostConnect");
    g_real_flush = (vmost_flush_fn)dlsym(RTLD_NEXT, "vmostMostPacketizerFlush");
    if (g_is_apnl6 && g_obs_fd < 0) {
        int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd >= 0) {
            memset(&g_obs_addr, 0, sizeof(g_obs_addr));
            g_obs_addr.sun_family = AF_UNIX;
            strncpy(g_obs_addr.sun_path, HUD_OEM_OBS_SOCK_PATH, sizeof(g_obs_addr.sun_path) - 1);

            memset(&g_log_addr, 0, sizeof(g_log_addr));
            g_log_addr.sun_family = AF_UNIX;
            strncpy(g_log_addr.sun_path, HUD_LOG_INGEST_SOCK_PATH, sizeof(g_log_addr.sun_path) - 1);

            g_obs_fd = fd;
            HudOemEvent rst;
            memset(&rst, 0, sizeof(rst));
            rst.magic[0] = HUD_OEM_MAGIC_0;
            rst.magic[1] = HUD_OEM_MAGIC_1;
            rst.kind     = HUD_OEM_EV_RESET;
            send_dgram(&g_obs_addr, &rst, sizeof(rst));
            char msg[128];
            int m = snprintf(msg, sizeof(msg), "[APNL6_SHIM] armed v0.15.8 pid=%ld", (long)getpid());
            if (m > 0) send_dgram(&g_log_addr, msg, (size_t)m);
        }
    }
#endif
}

static void ensure_init(void) {
    pthread_once(&g_init_once, do_init);
}

#ifndef APNL6_SHIM_HOST_TEST
__attribute__((constructor))
static void apnl6_shim_ctor(void) {
    ensure_init();
}
#endif

static void shim_msg_cb(const VMost_Msg_t *msg, void *user_data) {
    if (g_is_apnl6 && msg && msg->fblock_id == HUD_FBLOCK_ID && msg->inst_id == HUD_INST_ID &&
        (msg->op_type == 0x0Du || msg->op_type == 0x0Cu)) {
        if ((msg->func_id == HUD_FUNC_CREATE_INSTANCE || msg->func_id == HUD_FUNC_GET_INSTANCE) &&
            msg->data && msg->data_len >= 4) {
            uint16_t handle = rd_be16(msg->data);
            uint16_t inst_id = rd_be16(msg->data + 2);
            ShimRole role = track_consume_handle_role(handle);
            if (role != ROLE_NONE && inst_id != 0) {
                pthread_mutex_lock(&g_track_mu);
                bind_learned_role_locked(role, inst_id);
                pthread_mutex_unlock(&g_track_mu);
                if (role == ROLE_TOPFRAME || role == ROLE_OTHER_FRAME ||
                    role == ROLE_ICON1 || role == ROLE_ICON2) {
                    char line[128];
                    int n = snprintf(line, sizeof(line),
                                     "[APNL6_SHIM] learned role=%u func=0x%04x handle=%u -> inst=0x%04x",
                                     (unsigned)role, (unsigned)msg->func_id,
                                     (unsigned)handle, (unsigned)inst_id);
                    if (n > 0) shim_log_line(line);
                }
            }
        } else if (msg->func_id == HUD_FUNC_SET_VISIBILITY ||
                   msg->func_id == HUD_FUNC_RELEASE_INSTANCE ||
                   msg->func_id == HUD_FUNC_SWITCH_VISIBILITY ||
                   msg->func_id == HUD_FUNC_TEXTAREA_SET_TEXT ||
                   msg->func_id == HUD_FUNC_IMAGE_ADD_BITMAP ||
                   msg->func_id == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS) {
            HudOemEvent ack;
            memset(&ack, 0, sizeof(ack));
            ack.magic[0] = HUD_OEM_MAGIC_0;
            ack.magic[1] = HUD_OEM_MAGIC_1;
            ack.kind     = HUD_OEM_EV_HW_ACK;
            ack.func_id  = msg->func_id;
            ack.obj_inst = (msg->data && msg->data_len >= 2) ? rd_be16(msg->data) : 0;
            ack.op_type  = (uint16_t)(msg->op_type & 0xFFFFu);
            send_dgram(&g_obs_addr, &ack, sizeof(ack));
        } else if (msg->func_id == HUD_FUNC_TERMINAL_INTERFACE) {
            int emit_flush_ack = 0;
            pthread_mutex_lock(&g_track_mu);
            if (g_pending_flush_acks > 0) {
                g_pending_flush_acks--;
                emit_flush_ack = 1;
            }
            pthread_mutex_unlock(&g_track_mu);
            if (emit_flush_ack) {
                HudOemEvent ack;
                memset(&ack, 0, sizeof(ack));
                ack.magic[0] = HUD_OEM_MAGIC_0;
                ack.magic[1] = HUD_OEM_MAGIC_1;
                ack.kind     = HUD_OEM_EV_HW_ACK;
                ack.func_id  = HUD_FUNC_TERMINAL_INTERFACE;
                ack.obj_inst = 0;
                ack.op_type  = (uint16_t)(msg->op_type & 0xFFFFu);
                send_dgram(&g_obs_addr, &ack, sizeof(ack));
            }
        }
    }
    if (g_real_msg_cb) {
        g_real_msg_cb(msg, g_real_user_data ? g_real_user_data : user_data);
    }
}

int vmostConnect(VMost_MsgReceivedCb msg_cb, void *user_data, uint8_t use_glib_mainloop) {
    ensure_init();
    if (!g_real_connect) return -1;
    if (g_is_apnl6 && msg_cb) {
        g_real_msg_cb = msg_cb;
        g_real_user_data = user_data;
        return g_real_connect(shim_msg_cb, user_data, use_glib_mainloop);
    }
    return g_real_connect(msg_cb, user_data, use_glib_mainloop);
}

/* Tiny stack-friendly action plan constructed under g_track_mu, executed unlocked. */
typedef struct {
    uint16_t dev_addr;
    uint32_t pkt_mode;
    /* Pre-draw missing attribute sync (before first 0x021D/0x021E/0x021F/0x0215) */
    uint16_t attr_inst;
    uint8_t  attr_mask;
    uint8_t  attr_lc;
    uint8_t  attr_lw;
    uint8_t  attr_fm;
    uint8_t  attr_fc;
    /* Pre-TopFrame vis=1 cached icon replay (payload staged in static g_replay_buf) */
    int      replay_snap;
    uint16_t snap_other_icon;
    /* Pre-TopFrame vis=1 hides/shows for shared widgets */
    uint16_t pre_hide_insts[8];
    int      pre_hide_count;
    uint16_t pre_show_insts[8];
    int      pre_show_count;
    /* Post-send visibility alignment (after 0x020E icon/lane swap or late OEM write) */
    uint16_t post_hide_inst;
    uint16_t post_show_inst;
} ShimActionPlan;

static void plan_add_pre_hide(ShimActionPlan *plan, uint16_t inst) {
    if (inst == 0 || plan->pre_hide_count >= 8) return;
    plan->pre_hide_insts[plan->pre_hide_count++] = inst;
}

static void plan_add_pre_show(ShimActionPlan *plan, uint16_t inst) {
    if (inst == 0 || plan->pre_show_count >= 8) return;
    plan->pre_show_insts[plan->pre_show_count++] = inst;
}

/* Shared guard executed before TopFrame (0x0001) becomes visible via 0x0204 or 0x020E. */
static void prepare_topframe_show_locked(ShimActionPlan *plan) {
    rec_commit_locked();
    uint8_t touched = g_alert_touched_mask;
    if (!(touched & TOUCH_ICON_DRAWN)) {
        if (g_oem_icon_wanted && g_snap.valid && g_snap.inst_id != 0) {
            /* apnnavc reused its cached icon without redrawing; CarPlay may have
             * overwritten VRAM -> atomically replay OEM's cached icon before vis=1. */
            plan->replay_snap = 1;
            plan->snap_other_icon = other_icon_locked(g_snap.inst_id);
            g_oem_icon_front = g_snap.inst_id;
        } else if (!g_oem_icon_wanted) {
            /* OEM explicitly hid icon (text-only alert) -> ensure both CarPlay icons hidden. */
            plan_add_pre_hide(plan, g_icon1_inst);
            plan_add_pre_hide(plan, g_icon2_inst);
        }
    } else {
        /* Prefer the buffer freshly drawn in THIS alert (handles high-priority TopFrame vis=1
         * arriving ahead of 0x020E); fall back to last known OEM front. */
        uint16_t target_icon = g_alert_drawn_icon_inst ? g_alert_drawn_icon_inst : g_oem_icon_front;
        if (target_icon != 0) {
            g_oem_icon_front = target_icon;
            plan_add_pre_hide(plan, other_icon_locked(target_icon));
            plan_add_pre_show(plan, target_icon);
        }
    }

    /* For every non-icon shared widget:
     *  - If OEM touched it this alert, force vis=1 (fixes apnnavc skipping 0x0204(w,1)
     *    when CarPlay had show_street=0 / show_distance=0 or a previous alert hid it).
     *  - Otherwise hide it to prevent stale CarPlay text/lanes overlapping the warning,
     *    and record in g_shim_hid_mask so any late OEM write auto-unhides it. */
    g_shim_hid_mask = 0;
    struct { uint16_t inst; uint8_t bit; } widgets[5] = {
        { g_dist_inst,   TOUCH_DIST   },
        { g_unit_inst,   TOUCH_UNIT   },
        { g_lane1_inst,  TOUCH_LANE1  },
        { g_lane2_inst,  TOUCH_LANE2  },
        { g_street_inst, TOUCH_STREET }
    };
    for (int i = 0; i < 5; i++) {
        if (widgets[i].inst == 0) continue;
        if (touched & widgets[i].bit) {
            plan_add_pre_show(plan, widgets[i].inst);
        } else {
            plan_add_pre_hide(plan, widgets[i].inst);
            g_shim_hid_mask |= widgets[i].bit;
        }
    }
    g_topframe_oem_active = 1;
}

int vmostMostMsgSend(VMost_Msg_t *msg) {
    ensure_init();

    HudOemEvent ev;
    int emit = 0;
    int emit_before_send = 0;
    ShimActionPlan plan;
    memset(&plan, 0, sizeof(plan));

    if (g_is_apnl6 && msg && msg->fblock_id == HUD_FBLOCK_ID && msg->inst_id == HUD_INST_ID && msg->data) {
        memset(&ev, 0, sizeof(ev));
        ev.magic[0] = HUD_OEM_MAGIC_0;
        ev.magic[1] = HUD_OEM_MAGIC_1;
        ev.func_id  = msg->func_id;
        ev.op_type  = (uint16_t)(msg->op_type & 0xFFFFu);
        plan.dev_addr = msg->dev_addr;
        plan.pkt_mode = msg->reserved_14;

        if (msg->func_id == HUD_FUNC_CREATE_INSTANCE && msg->data_len >= 4) {
            uint16_t handle = rd_be16(msg->data);
            uint8_t obj_type = msg->data[2];
            char name[64];
            name[0] = '\0';
            if (msg->data_len > 4) {
                decode_most_ascii(msg->data + 4, (uint16_t)(msg->data_len - 4), name, sizeof(name));
            }
            ShimRole role = classify_widget_name(name, obj_type == HUD_TYPE_FRAME);
            track_set_handle_role(handle, role);
        } else if (msg->func_id == HUD_FUNC_GET_INSTANCE && msg->data_len >= 4) {
            uint16_t handle = rd_be16(msg->data);
            char name[64];
            name[0] = '\0';
            decode_most_ascii(msg->data + 2, (uint16_t)(msg->data_len - 2), name, sizeof(name));
            ShimRole role = classify_widget_name(name, 0);
            track_set_handle_role(handle, role);
        } else if (msg->func_id == HUD_FUNC_SET_VISIBILITY && msg->data_len >= 3) {
            uint16_t obj_inst = rd_be16(msg->data);
            uint8_t vis = msg->data[2];
            pthread_mutex_lock(&g_track_mu);
            g_last_draw_inst = 0;
            int is_frame = track_is_frame_locked(obj_inst);
            if (is_frame) {
                ev.kind     = HUD_OEM_EV_SET_VIS;
                ev.obj_inst = obj_inst;
                ev.val      = vis;
                emit = 1;
                emit_before_send = (vis != 0) ? 1 : 0;

                if (obj_inst == g_topframe_inst && g_topframe_inst != 0) {
                    if (vis != 0 && !g_topframe_oem_active) {
                        prepare_topframe_show_locked(&plan);
                    } else if (vis == 0) {
                        /* Only clear alert tracking when an active TopFrame actually closes
                         * (1 -> 0); a prelude vis=0 before vis=1 must not wipe freshly written
                         * text/icon state. */
                        clear_topframe_alert_state_locked();
                    }
                }
            } else if (obj_inst != 0) {
                ev.kind     = HUD_OEM_EV_CHILD_TOUCH;
                ev.obj_inst = obj_inst;
                ev.val      = vis;
                emit = 1;
                emit_before_send = 1;
                uint8_t tbit = widget_touch_bit_locked(obj_inst);
                if (tbit != 0) {
                    if (vis != 0) {
                        g_alert_touched_mask |= tbit;
                        g_shim_hid_mask &= (uint8_t)~tbit;
                    } else {
                        g_alert_touched_mask &= (uint8_t)~tbit;
                    }
                } else if (is_shared_icon_locked(obj_inst)) {
                    uint8_t ibit = (obj_inst == g_icon1_inst) ? 0x01u : 0x02u;
                    if (vis != 0) {
                        g_oem_icon_front = obj_inst;
                        g_alert_drawn_icon_inst = obj_inst;
                        g_oem_icon_wanted = 1;
                        g_icon_explicit_hide_mask &= (uint8_t)~ibit;
                        if (g_rec.active && g_rec.inst_id == obj_inst) rec_commit_locked();
                    } else {
                        g_icon_explicit_hide_mask |= ibit;
                        if (obj_inst == g_oem_icon_front ||
                            (g_icon_explicit_hide_mask & 0x03u) == 0x03u) {
                            g_oem_icon_wanted = 0;
                        }
                    }
                }
            }
            pthread_mutex_unlock(&g_track_mu);
        } else if (msg->func_id == HUD_FUNC_RELEASE_INSTANCE && msg->data_len >= 2) {
            uint16_t obj_inst = rd_be16(msg->data);
            pthread_mutex_lock(&g_track_mu);
            g_last_draw_inst = 0;
            int is_frame = track_is_frame_locked(obj_inst);
            release_learned_inst_locked(obj_inst);
            pthread_mutex_unlock(&g_track_mu);
            if (is_frame) {
                ev.kind     = HUD_OEM_EV_RELEASE;
                ev.obj_inst = obj_inst;
                emit = 1;
                emit_before_send = 0;
            }
        } else if (msg->func_id == HUD_FUNC_SWITCH_VISIBILITY && msg->data_len >= 4) {
            uint16_t inst_off = rd_be16(msg->data);
            uint16_t inst_on  = rd_be16(msg->data + 2);
            pthread_mutex_lock(&g_track_mu);
            g_last_draw_inst = 0;
            int frame_sw = (track_is_frame_locked(inst_off) || track_is_frame_locked(inst_on));
            if (frame_sw) {
                if (inst_on != 0) track_add_frame_locked(inst_on);
                if (inst_off == g_topframe_inst && inst_on != g_topframe_inst) {
                    clear_topframe_alert_state_locked();
                } else if (inst_on == g_topframe_inst && g_topframe_inst != 0 && !g_topframe_oem_active) {
                    prepare_topframe_show_locked(&plan);
                }
                ev.kind       = HUD_OEM_EV_SWITCH_VIS;
                ev.obj_inst   = inst_off;
                ev.extra_inst = inst_on;
                emit = 1;
                emit_before_send = (inst_on != 0) ? 1 : 0;
            } else if (inst_off != 0 || inst_on != 0) {
                ev.kind       = HUD_OEM_EV_CHILD_TOUCH;
                ev.obj_inst   = inst_off;
                ev.extra_inst = inst_on;
                ev.val        = 1;
                emit = 1;
                emit_before_send = 1;
                if (is_shared_icon_locked(inst_on)) {
                    g_oem_icon_front = inst_on;
                    g_alert_drawn_icon_inst = inst_on;
                    g_oem_icon_wanted = 1;
                    g_icon_explicit_hide_mask = 0;
                    g_alert_touched_mask |= TOUCH_ICON_DRAWN;
                    if (g_rec.active && g_rec.inst_id == inst_on) {
                        rec_commit_locked();
                    }
                    /* Enforce exact double-buffer visibility after 0x020E so prior CarPlay flips
                     * can never leave the newly drawn OEM icon hidden or the old CarPlay buffer shown. */
                    plan.post_hide_inst = other_icon_locked(inst_on);
                    plan.post_show_inst = inst_on;
                } else if (inst_on == 0 && is_shared_icon_locked(inst_off)) {
                    if (inst_off == g_oem_icon_front) g_oem_icon_wanted = 0;
                } else if (is_shared_lane_locked(inst_on)) {
                    uint16_t other_lane = other_lane_locked(inst_on);
                    uint8_t on_tbit = widget_touch_bit_locked(inst_on);
                    uint8_t off_tbit = widget_touch_bit_locked(other_lane);
                    g_alert_touched_mask |= on_tbit;
                    g_alert_touched_mask &= (uint8_t)~off_tbit;
                    g_shim_hid_mask &= (uint8_t)~on_tbit;
                    plan.post_hide_inst = other_lane;
                    plan.post_show_inst = inst_on;
                } else {
                    uint8_t on_tbit = widget_touch_bit_locked(inst_on);
                    if (on_tbit != 0) {
                        g_alert_touched_mask |= on_tbit;
                        g_shim_hid_mask &= (uint8_t)~on_tbit;
                    }
                }
            }
            pthread_mutex_unlock(&g_track_mu);
        } else if (msg->func_id == HUD_FUNC_TEXTAREA_SET_TEXT && msg->data_len >= 2) {
            uint16_t obj_inst = rd_be16(msg->data);
            int nonempty = (msg->data_len > 2) ? most_text_is_nonempty(msg->data + 2, (uint16_t)(msg->data_len - 2)) : 0;
            pthread_mutex_lock(&g_track_mu);
            g_last_draw_inst = 0;
            if (obj_inst != 0 && !track_is_frame_locked(obj_inst)) {
                ev.kind     = HUD_OEM_EV_CHILD_TOUCH;
                ev.obj_inst = obj_inst;
                emit = 1;
                emit_before_send = 1;
                uint8_t tbit = widget_touch_bit_locked(obj_inst);
                if (tbit != 0) {
                    if (nonempty) {
                        g_alert_touched_mask |= tbit;
                        if (g_topframe_oem_active && (g_shim_hid_mask & tbit)) {
                            g_shim_hid_mask &= (uint8_t)~tbit;
                            plan.post_show_inst = obj_inst;
                        }
                    } else {
                        g_alert_touched_mask &= (uint8_t)~tbit;
                    }
                }
            }
            pthread_mutex_unlock(&g_track_mu);
        } else if (msg->func_id == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS && msg->data_len >= 2) {
            uint16_t obj_inst = rd_be16(msg->data);
            pthread_mutex_lock(&g_track_mu);
            g_last_draw_inst = 0;
            if (obj_inst != 0 && !track_is_frame_locked(obj_inst)) {
                ev.kind     = HUD_OEM_EV_CHILD_TOUCH;
                ev.obj_inst = obj_inst;
                emit = 1;
                emit_before_send = 1;
                /* Mark all cached draw attributes as needing hardware resync before first draw cmd. */
                OemAttrCache *a = attr_get_or_create_locked(obj_inst);
                if (a) a->needs_sync = ATTR_BIT_ALL;
                if (is_shared_icon_locked(obj_inst)) {
                    memset(&g_rec, 0, sizeof(g_rec));
                    g_rec.active  = 1;
                    g_rec.inst_id = obj_inst;
                }
            }
            pthread_mutex_unlock(&g_track_mu);
        } else if ((msg->func_id == HUD_FUNC_IMAGE_SET_LINE_COLOR ||
                    msg->func_id == HUD_FUNC_IMAGE_SET_LINE_WIDTH ||
                    msg->func_id == HUD_FUNC_IMAGE_SET_FILL_MODE  ||
                    msg->func_id == HUD_FUNC_IMAGE_SET_FILL_COLOR) && msg->data_len >= 3) {
            uint16_t obj_inst = rd_be16(msg->data);
            uint8_t val = msg->data[2];
            pthread_mutex_lock(&g_track_mu);
            OemAttrCache *a = attr_get_or_create_locked(obj_inst);
            if (a) {
                if (msg->func_id == HUD_FUNC_IMAGE_SET_LINE_COLOR) {
                    a->line_color = val;
                    a->valid_mask |= ATTR_BIT_LC;
                    a->needs_sync &= (uint8_t)~ATTR_BIT_LC;
                } else if (msg->func_id == HUD_FUNC_IMAGE_SET_LINE_WIDTH) {
                    a->line_width = val;
                    a->valid_mask |= ATTR_BIT_LW;
                    a->needs_sync &= (uint8_t)~ATTR_BIT_LW;
                } else if (msg->func_id == HUD_FUNC_IMAGE_SET_FILL_MODE) {
                    a->fill_mode = val;
                    a->valid_mask |= ATTR_BIT_FM;
                    a->needs_sync &= (uint8_t)~ATTR_BIT_FM;
                } else {
                    a->fill_color = val;
                    a->valid_mask |= ATTR_BIT_FC;
                    a->needs_sync &= (uint8_t)~ATTR_BIT_FC;
                }
            }
            if (g_rec.active && g_rec.inst_id == obj_inst) {
                rec_append_locked(msg->func_id, msg->op_type, msg->data, msg->data_len);
            }
            pthread_mutex_unlock(&g_track_mu);
        } else if ((msg->func_id == HUD_FUNC_IMAGE_ADD_BITMAP ||
                    msg->func_id == HUD_FUNC_IMAGE_ADD_POLYGON ||
                    msg->func_id == HUD_FUNC_IMAGE_ADD_CIRCLE ||
                    msg->func_id == HUD_FUNC_IMAGE_ADD_CIRCLE_DIA) && msg->data_len >= 2) {
            uint16_t obj_inst = rd_be16(msg->data);
            pthread_mutex_lock(&g_track_mu);
            if (obj_inst != 0 && !track_is_frame_locked(obj_inst)) {
                /* Before the very first draw primitive after 0x0220, resync any draw attributes
                 * apnnavc skipped because its RAM cache matched (while CarPlay mutated HUD VRAM). */
                OemAttrCache *a = attr_find_locked(obj_inst);
                uint8_t missing = a ? (uint8_t)(a->needs_sync & a->valid_mask) : 0u;
                if (missing != 0) {
                    plan.attr_inst = obj_inst;
                    plan.attr_mask = missing;
                    plan.attr_lc   = a->line_color;
                    plan.attr_lw   = a->line_width;
                    plan.attr_fm   = a->fill_mode;
                    plan.attr_fc   = a->fill_color;
                    a->needs_sync  = 0;
                } else if (a) {
                    a->needs_sync = 0;
                }
                if (g_rec.active && g_rec.inst_id == obj_inst) {
                    /* Snapshot stays 100% self-contained: prepend any resynced attributes before primitive. */
                    if (missing & ATTR_BIT_LC)
                        rec_append_u16_u8_locked(HUD_FUNC_IMAGE_SET_LINE_COLOR, VMOST_OP_SET, obj_inst, plan.attr_lc);
                    if (missing & ATTR_BIT_LW)
                        rec_append_u16_u8_locked(HUD_FUNC_IMAGE_SET_LINE_WIDTH, VMOST_OP_START_RESULT, obj_inst, plan.attr_lw);
                    if (missing & ATTR_BIT_FM)
                        rec_append_u16_u8_locked(HUD_FUNC_IMAGE_SET_FILL_MODE, VMOST_OP_START_RESULT, obj_inst, plan.attr_fm);
                    if (missing & ATTR_BIT_FC)
                        rec_append_u16_u8_locked(HUD_FUNC_IMAGE_SET_FILL_COLOR, VMOST_OP_START_RESULT, obj_inst, plan.attr_fc);
                    rec_append_locked(msg->func_id, msg->op_type, msg->data, msg->data_len);
                    g_rec.has_draw = 1;
                }
                if (is_shared_icon_locked(obj_inst)) {
                    g_alert_touched_mask |= TOUCH_ICON_DRAWN;
                    g_alert_drawn_icon_inst = obj_inst;
                    g_oem_icon_wanted = 1;
                } else {
                    uint8_t tbit = widget_touch_bit_locked(obj_inst);
                    if (tbit != 0) {
                        g_alert_touched_mask |= tbit;
                        if (g_topframe_oem_active && (g_shim_hid_mask & tbit)) {
                            g_shim_hid_mask &= (uint8_t)~tbit;
                            plan.post_show_inst = obj_inst;
                        }
                    }
                }
                if (g_last_draw_inst != obj_inst) {
                    g_last_draw_inst = obj_inst;
                    ev.kind     = HUD_OEM_EV_CHILD_TOUCH;
                    ev.obj_inst = obj_inst;
                    ev.val      = 1;
                    emit = 1;
                    emit_before_send = 1;
                }
            }
            pthread_mutex_unlock(&g_track_mu);
        }
    }

    if (!g_real_send) return -1;

    /* For OEM start/draw events, notify hud_bridge BEFORE transmitting so CarPlay freezes ASAP. */
    if (emit && emit_before_send) {
        send_dgram(&g_obs_addr, &ev, sizeof(ev));
    }

    /* 1. Resync any apnnavc-cached draw attributes BEFORE the first 0x021D/0x021E/0x021F/0x0215. */
    if (plan.attr_mask != 0 && plan.attr_inst != 0) {
        if (plan.attr_mask & ATTR_BIT_LC)
            send_injected_u16_u8(plan.dev_addr, plan.pkt_mode, HUD_FUNC_IMAGE_SET_LINE_COLOR, VMOST_OP_SET, plan.attr_inst, plan.attr_lc);
        if (plan.attr_mask & ATTR_BIT_LW)
            send_injected_u16_u8(plan.dev_addr, plan.pkt_mode, HUD_FUNC_IMAGE_SET_LINE_WIDTH, VMOST_OP_START_RESULT, plan.attr_inst, plan.attr_lw);
        if (plan.attr_mask & ATTR_BIT_FM)
            send_injected_u16_u8(plan.dev_addr, plan.pkt_mode, HUD_FUNC_IMAGE_SET_FILL_MODE, VMOST_OP_START_RESULT, plan.attr_inst, plan.attr_fm);
        if (plan.attr_mask & ATTR_BIT_FC)
            send_injected_u16_u8(plan.dev_addr, plan.pkt_mode, HUD_FUNC_IMAGE_SET_FILL_COLOR, VMOST_OP_START_RESULT, plan.attr_inst, plan.attr_fc);
    }

    /* 2. Replay cached OEM GuidingIcon BEFORE TopFrame vis=1 if apnnavc skipped redrawing it. */
    if (plan.replay_snap) {
        pthread_mutex_lock(&g_replay_mu);
        pthread_mutex_lock(&g_track_mu);
        int do_replay = (g_snap.valid && g_snap.inst_id != 0);
        if (do_replay) {
            g_replay_buf = g_snap;
        }
        pthread_mutex_unlock(&g_track_mu);
        if (do_replay) {
            send_injected_u16(plan.dev_addr, plan.pkt_mode, HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS,
                              VMOST_OP_START_RESULT, g_replay_buf.inst_id);
            for (uint16_t i = 0; i < g_replay_buf.count; i++) {
                const SnapCmd *c = &g_replay_buf.cmds[i];
                send_injected_raw(plan.dev_addr, plan.pkt_mode, c->func_id, c->op_type, c->data, c->data_len);
            }
            if (plan.snap_other_icon != 0) {
                send_injected_u16_u8(plan.dev_addr, plan.pkt_mode, HUD_FUNC_SET_VISIBILITY,
                                     VMOST_OP_START_RESULT, plan.snap_other_icon, 0);
            }
            send_injected_u16_u8(plan.dev_addr, plan.pkt_mode, HUD_FUNC_SET_VISIBILITY,
                                 VMOST_OP_START_RESULT, g_replay_buf.inst_id, 1);
            char line[128];
            int n = snprintf(line, sizeof(line),
                             "[APNL6_SHIM] replayed cached OEM icon inst=0x%04x cmds=%u bytes=%u before TopFrame vis=1",
                             (unsigned)g_replay_buf.inst_id, (unsigned)g_replay_buf.count,
                             (unsigned)g_replay_buf.total_bytes);
            if (n > 0) shim_log_line(line);
        }
        pthread_mutex_unlock(&g_replay_mu);
    }

    /* 3. Hide untouched CarPlay-dirty widgets and force-show OEM-touched widgets BEFORE TopFrame vis=1. */
    for (int i = 0; i < plan.pre_hide_count; i++) {
        send_injected_u16_u8(plan.dev_addr, plan.pkt_mode, HUD_FUNC_SET_VISIBILITY,
                             VMOST_OP_START_RESULT, plan.pre_hide_insts[i], 0);
    }
    for (int i = 0; i < plan.pre_show_count; i++) {
        send_injected_u16_u8(plan.dev_addr, plan.pkt_mode, HUD_FUNC_SET_VISIBILITY,
                             VMOST_OP_START_RESULT, plan.pre_show_insts[i], 1);
    }

    /* Forward apnl6's original message untouched. */
    int rc = g_real_send(msg);

    /* 4. Post-send visibility enforcement (after 0x020E icon/lane swap or late OEM text/lane write). */
    if (plan.post_hide_inst != 0) {
        send_injected_u16_u8(plan.dev_addr, plan.pkt_mode, HUD_FUNC_SET_VISIBILITY,
                             VMOST_OP_START_RESULT, plan.post_hide_inst, 0);
    }
    if (plan.post_show_inst != 0) {
        send_injected_u16_u8(plan.dev_addr, plan.pkt_mode, HUD_FUNC_SET_VISIBILITY,
                             VMOST_OP_START_RESULT, plan.post_show_inst, 1);
    }

    /* For OEM clear/release events, notify hud_bridge AFTER transmitting so vis=0 enters vmostd first. */
    if (emit && !emit_before_send) {
        send_dgram(&g_obs_addr, &ev, sizeof(ev));
    }
    return rc;
}

int vmostMostPacketizerFlush(uint16_t tgt_addr, uint8_t fblock_id, uint8_t inst_id,
                             uint16_t func_id, uint32_t op_type) {
    ensure_init();
    if (!g_real_flush) return -1;
    if (g_is_apnl6 && fblock_id == HUD_FBLOCK_ID && inst_id == HUD_INST_ID) {
        pthread_mutex_lock(&g_track_mu);
        if (g_pending_flush_acks < 16) g_pending_flush_acks++;
        if (g_rec.active && g_rec.has_draw && !g_rec.overflow) {
            rec_commit_locked();
        }
        pthread_mutex_unlock(&g_track_mu);
    }
    int rc = g_real_flush(tgt_addr, fblock_id, inst_id, func_id, op_type);
    if (rc != 0 && g_is_apnl6 && fblock_id == HUD_FBLOCK_ID && inst_id == HUD_INST_ID) {
        pthread_mutex_lock(&g_track_mu);
        if (g_pending_flush_acks > 0) g_pending_flush_acks--;
        pthread_mutex_unlock(&g_track_mu);
    }
    return rc;
}
