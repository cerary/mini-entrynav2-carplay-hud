/*
 * Host unit tests for apnl6_shim.c state-preserving proxy & event observer.
 *
 * Simulates the real EntryNav2 apnnavc -> apnl6 -> HUD hardware pipeline:
 *   1. Dynamic widget/frame learning via 0x0200 CCreateInstance + ResultAck
 *   2. Exact reproduction of the "white rounded rectangle" bug:
 *      - Alert #1 draws orange (0x0B) rounded rect -> cutout (0x09) -> orange (0x0B) camera
 *      - CarPlay mutates HUD hardware draw attributes on 0x0005/0x0006 to white (0x04)
 *      - Alert #2 skips 0x0218/0x021B (apnnavc RAM cache hit!) before poly[0]
 *      - Verify apnl6_shim injects 0x0218(0x0B), 0x0219(1), 0x021C(3), 0x021B(0x0B)
 *        BEFORE poly[0] in the same PACK stream so HUD hardware renders orange!
 *   3. Double-buffer visibility alignment after 0x020E even if CarPlay flipped icon1/icon2
 *   4. Cached-icon alert (apnnavc skips redrawing identical consecutive camera):
 *      - CarPlay overwrote VRAM with white arrow and hid icon
 *      - Alert #3 sends only ComingStreet + TopFrame vis=1
 *      - Verify apnl6_shim replays the self-contained orange camera snapshot + aligns vis
 *        BEFORE TopFrame vis=1, and hides untouched CarPlay dist/unit/lanes in-process!
 *   5. Text-only alert (OEM explicitly hides icons via 0x0204 vis=0) does NOT replay icon
 *   6. High-priority queue race (TopFrame vis=1 arrives before late 0x0210 ComingStreet)
 *      auto-unhides ComingStreet in-process right after 0x0210.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/un.h>

#include "hud_oem_obs.h"

#define APNL6_SHIM_HOST_TEST 1

typedef struct {
    uint16_t func_id;
    uint32_t op_type;
    uint32_t pkt_mode;
    uint16_t data_len;
    uint8_t  data[256];
} TxRec;

#define MAX_TX_RECS 512
static TxRec g_tx[MAX_TX_RECS];
static int   g_tx_count = 0;
static int   g_flush_count = 0;

/* Simulated HUD hardware state (to verify pixel-level final outcome!) */
typedef struct {
    uint8_t vis;
    uint8_t lc, lw, fm, fc;
    int     poly_count;
    uint8_t poly_lc[32];
    uint8_t poly_fc[32];
} HwWidget;

static HwWidget g_hw[32];
static int g_obs_ev_count = 0;
static HudOemEvent g_obs_evs[64];

void apnl6_test_on_dgram(const struct sockaddr_un *dst, const void *buf, size_t len) {
    (void)dst;
    if (len == sizeof(HudOemEvent)) {
        const HudOemEvent *ev = (const HudOemEvent *)buf;
        if (ev->magic[0] == HUD_OEM_MAGIC_0 && ev->magic[1] == HUD_OEM_MAGIC_1 &&
            g_obs_ev_count < 64) {
            g_obs_evs[g_obs_ev_count++] = *ev;
        }
    }
}

#include "../src/apnl6_shim.c"

static int mock_real_send(VMost_Msg_t *msg) {
    assert(g_tx_count < MAX_TX_RECS);
    TxRec *r = &g_tx[g_tx_count++];
    r->func_id  = msg->func_id;
    r->op_type  = msg->op_type;
    r->pkt_mode = msg->reserved_14;
    r->data_len = msg->data_len;
    if (msg->data && msg->data_len <= sizeof(r->data)) {
        memcpy(r->data, msg->data, msg->data_len);
    }

    /* Apply to simulated HUD hardware */
    if (msg->fblock_id == HUD_FBLOCK_ID && msg->inst_id == HUD_INST_ID && msg->data) {
        uint16_t inst = (msg->data_len >= 2) ? rd_be16(msg->data) : 0;
        if (inst > 0 && inst < 32) {
            if (msg->func_id == HUD_FUNC_SET_VISIBILITY && msg->data_len >= 3) {
                g_hw[inst].vis = msg->data[2];
            } else if (msg->func_id == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS) {
                g_hw[inst].poly_count = 0;
            } else if (msg->func_id == HUD_FUNC_IMAGE_SET_LINE_COLOR && msg->data_len >= 3) {
                g_hw[inst].lc = msg->data[2];
            } else if (msg->func_id == HUD_FUNC_IMAGE_SET_LINE_WIDTH && msg->data_len >= 3) {
                g_hw[inst].lw = msg->data[2];
            } else if (msg->func_id == HUD_FUNC_IMAGE_SET_FILL_MODE && msg->data_len >= 3) {
                g_hw[inst].fm = msg->data[2];
            } else if (msg->func_id == HUD_FUNC_IMAGE_SET_FILL_COLOR && msg->data_len >= 3) {
                g_hw[inst].fc = msg->data[2];
            } else if (msg->func_id == HUD_FUNC_IMAGE_ADD_POLYGON) {
                int idx = g_hw[inst].poly_count;
                if (idx < 32) {
                    g_hw[inst].poly_lc[idx] = g_hw[inst].lc;
                    g_hw[inst].poly_fc[idx] = g_hw[inst].fc;
                    g_hw[inst].poly_count++;
                }
            }
        }
        if (msg->func_id == HUD_FUNC_SWITCH_VISIBILITY && msg->data_len >= 4) {
            uint16_t off = rd_be16(msg->data);
            uint16_t on  = rd_be16(msg->data + 2);
            if (off > 0 && off < 32) g_hw[off].vis = 0;
            if (on  > 0 && on  < 32) g_hw[on].vis  = 1;
        }
    }
    return 0;
}

static int mock_real_flush(uint16_t tgt_addr, uint8_t fblock_id, uint8_t inst_id,
                           uint16_t func_id, uint32_t op_type) {
    (void)tgt_addr; (void)fblock_id; (void)inst_id; (void)func_id; (void)op_type;
    g_flush_count++;
    return 0;
}

static void reset_env(void) {
    memset(g_tx, 0, sizeof(g_tx));
    g_tx_count = 0;
    g_flush_count = 0;
    memset(g_hw, 0, sizeof(g_hw));
    memset(g_obs_evs, 0, sizeof(g_obs_evs));
    g_obs_ev_count = 0;

    g_pending_handle_count = 0;
    g_frame_inst_count = 0;
    g_last_draw_inst = 0;
    g_pending_flush_acks = 0;
    g_topframe_inst = g_street_inst = g_dist_inst = g_unit_inst = 0;
    g_icon1_inst = g_icon2_inst = g_lane1_inst = g_lane2_inst = 0;
    g_attr_count = 0;
    memset(&g_rec, 0, sizeof(g_rec));
    memset(&g_snap, 0, sizeof(g_snap));
    g_oem_icon_front = 0;
    g_alert_drawn_icon_inst = 0;
    g_oem_icon_wanted = 0;
    g_icon_explicit_hide_mask = 0;
    g_topframe_oem_active = 0;
    g_alert_touched_mask = 0;
    g_shim_hid_mask = 0;

    g_is_apnl6 = 1;
    g_real_send = mock_real_send;
    g_real_flush = mock_real_flush;
}

static void oem_create(uint16_t handle, uint8_t type, const char *name, uint16_t inst_id) {
    uint8_t buf[64];
    size_t slen = strlen(name);
    wr_be16(buf, handle);
    buf[2] = type;
    buf[3] = 0x00;
    buf[4] = 0x01; /* ASCII MOSTString */
    memcpy(buf + 5, name, slen + 1);
    VMost_Msg_t m = { 0x0101, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_CREATE_INSTANCE, 0,
                      VMOST_OP_START_RES_ACK, (uint16_t)(5 + slen + 1), 0, buf, 2 };
    vmostMostMsgSend(&m);

    uint8_t ack[4];
    wr_be16(ack, handle);
    wr_be16(ack + 2, inst_id);
    VMost_Msg_t r = { 0x0101, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_CREATE_INSTANCE, 0,
                      0x0D, 4, 0, ack, 0 };
    shim_msg_cb(&r, NULL);
}

static void oem_u16_u8(uint16_t func, uint32_t op, uint16_t inst, uint8_t val) {
    uint8_t buf[3];
    wr_be16(buf, inst);
    buf[2] = val;
    VMost_Msg_t m = { 0x0101, HUD_FBLOCK_ID, HUD_INST_ID, func, 0, op, 3, 0, buf, 2 };
    vmostMostMsgSend(&m);
}

static void oem_u16(uint16_t func, uint32_t op, uint16_t inst) {
    uint8_t buf[2];
    wr_be16(buf, inst);
    VMost_Msg_t m = { 0x0101, HUD_FBLOCK_ID, HUD_INST_ID, func, 0, op, 2, 0, buf, 2 };
    vmostMostMsgSend(&m);
}

static void oem_switch_vis(uint16_t off, uint16_t on) {
    uint8_t buf[4];
    wr_be16(buf, off);
    wr_be16(buf + 2, on);
    VMost_Msg_t m = { 0x0101, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_SWITCH_VISIBILITY, 0,
                      VMOST_OP_START_RESULT, 4, 0, buf, 2 };
    vmostMostMsgSend(&m);
}

static void oem_poly(uint16_t inst, uint16_t x0, uint16_t y0) {
    uint8_t buf[14];
    wr_be16(buf, inst);
    wr_be16(buf + 2, 0);
    buf[4] = 3; /* fill */
    buf[5] = 2; /* 2 pts */
    wr_be16(buf + 6, x0);
    wr_be16(buf + 8, y0);
    wr_be16(buf + 10, (uint16_t)(x0 + 10));
    wr_be16(buf + 12, (uint16_t)(y0 + 10));
    VMost_Msg_t m = { 0x0101, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_IMAGE_ADD_POLYGON, 0,
                      VMOST_OP_START_RESULT, sizeof(buf), 0, buf, 2 };
    vmostMostMsgSend(&m);
}

static void oem_text(uint16_t inst, const char *txt) {
    uint8_t buf[64];
    size_t slen = strlen(txt);
    wr_be16(buf, inst);
    buf[2] = 0x01;
    memcpy(buf + 3, txt, slen + 1);
    VMost_Msg_t m = { 0x0101, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_TEXTAREA_SET_TEXT, 0,
                      VMOST_OP_START_RES_ACK, (uint16_t)(3 + slen + 1), 0, buf, 2 };
    vmostMostMsgSend(&m);
}

static void learn_factory_layout(void) {
    oem_create(101, HUD_TYPE_FRAME,    "TopFrame",       0x0001);
    oem_create(102, HUD_TYPE_TEXTAREA, "ComingStreet",   0x0002);
    oem_create(103, HUD_TYPE_TEXTAREA, "Distance",       0x0003);
    oem_create(104, HUD_TYPE_TEXTAREA, "Unit",           0x0004);
    oem_create(105, HUD_TYPE_IMAGE,    "1.GuidingIcon",  0x0005);
    oem_create(106, HUD_TYPE_IMAGE,    "2.GuidingIcon",  0x0006);
    oem_create(107, HUD_TYPE_IMAGE,    "1.LaneGuidance", 0x0009);
    oem_create(108, HUD_TYPE_IMAGE,    "2.LaneGuidance", 0x000a);
    oem_create(112, HUD_TYPE_FRAME,    "TopFrame2",      0x000b);
    assert(g_topframe_inst == 0x0001);
    assert(g_street_inst == 0x0002);
    assert(g_dist_inst == 0x0003);
    assert(g_unit_inst == 0x0004);
    assert(g_icon1_inst == 0x0005);
    assert(g_icon2_inst == 0x0006);
    assert(g_lane1_inst == 0x0009);
    assert(g_lane2_inst == 0x000a);
}

static void simulate_carplay_overwrite(void) {
    /* CarPlay draws white (0x04) arrows into both 0x0005 & 0x0006, flips icon2 visible,
     * and shows Distance (0x0003), Unit (0x0004), Lane1 (0x0009), Street (0x0002). */
    g_hw[0x0005].lc = 0x04; g_hw[0x0005].fc = 0x04; g_hw[0x0005].lw = 3; g_hw[0x0005].fm = 2;
    g_hw[0x0005].poly_count = 1; g_hw[0x0005].poly_lc[0] = 0x04; g_hw[0x0005].poly_fc[0] = 0x04;
    g_hw[0x0005].vis = 0;

    g_hw[0x0006].lc = 0x04; g_hw[0x0006].fc = 0x04; g_hw[0x0006].lw = 3; g_hw[0x0006].fm = 2;
    g_hw[0x0006].poly_count = 1; g_hw[0x0006].poly_lc[0] = 0x04; g_hw[0x0006].poly_fc[0] = 0x04;
    g_hw[0x0006].vis = 1;

    g_hw[0x0002].vis = 1;
    g_hw[0x0003].vis = 1;
    g_hw[0x0004].vis = 1;
    g_hw[0x0009].vis = 1;
    g_hw[0x0001].vis = 1;
}

int main(void) {
    /* Test 1 & 2: Exact reproduction of the "white rounded rectangle" bug + fix verification */
    reset_env();
    learn_factory_layout();

    /* Alert #1 (first camera since boot: apnnavc cache was 0xFF so it sends all 4 attrs for 0x0005) */
    oem_text(0x0002, "Camera 60");
    oem_u16(HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS, VMOST_OP_START_RESULT, 0x0005);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_LINE_COLOR, VMOST_OP_SET,          0x0005, 0x0B);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_LINE_WIDTH, VMOST_OP_START_RESULT, 0x0005, 1);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_FILL_MODE,  VMOST_OP_START_RESULT, 0x0005, 3);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_FILL_COLOR, VMOST_OP_START_RESULT, 0x0005, 0x0B);
    oem_poly(0x0005, 10, 10); /* poly[0]: orange rounded rect */
    oem_u16_u8(HUD_FUNC_IMAGE_SET_LINE_COLOR, VMOST_OP_SET,          0x0005, 0x09);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_FILL_COLOR, VMOST_OP_START_RESULT, 0x0005, 0x09);
    oem_poly(0x0005, 20, 20); /* poly[1]: black cutout */
    oem_u16_u8(HUD_FUNC_IMAGE_SET_LINE_COLOR, VMOST_OP_SET,          0x0005, 0x0B);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_FILL_COLOR, VMOST_OP_START_RESULT, 0x0005, 0x0B);
    oem_poly(0x0005, 30, 30); /* poly[2]: orange camera body (ends at 0x0B!) */
    oem_switch_vis(0x0006, 0x0005);
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 1);
    vmostMostPacketizerFlush(0x0101, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_TERMINAL_INTERFACE, 0);

    assert(g_hw[0x0005].poly_count == 3);
    assert(g_hw[0x0005].poly_lc[0] == 0x0B && g_hw[0x0005].poly_fc[0] == 0x0B);
    assert(g_hw[0x0005].poly_lc[1] == 0x09 && g_hw[0x0005].poly_fc[1] == 0x09);
    assert(g_hw[0x0005].poly_lc[2] == 0x0B && g_hw[0x0005].poly_fc[2] == 0x0B);
    assert(g_hw[0x0005].vis == 1 && g_hw[0x0006].vis == 0);
    assert(g_snap.valid == 1 && g_snap.inst_id == 0x0005);

    /* Alert #1 clears */
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 0);

    /* CarPlay runs in between and overwrites HUD hardware attributes to WHITE (0x04), lw=3, fm=2! */
    simulate_carplay_overwrite();
    assert(g_hw[0x0005].lc == 0x04 && g_hw[0x0005].fc == 0x04);
    assert(g_hw[0x0005].vis == 0 && g_hw[0x0006].vis == 1);

    /* Alert #2: apnnavc draws into 0x0005 again, SKIPPING 0x0218/0x0219/0x021C/0x021B before poly[0]
     * because its RAM cache still holds (0x0B, 1, 3, 0x0B)! */
    oem_text(0x0002, "Camera 80");
    oem_u16(HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS, VMOST_OP_START_RESULT, 0x0005);
    oem_poly(0x0005, 10, 10); /* poly[0]: MUST render 0x0B ORANGE, NOT 0x04 WHITE! */
    oem_u16_u8(HUD_FUNC_IMAGE_SET_LINE_COLOR, VMOST_OP_SET,          0x0005, 0x09);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_FILL_COLOR, VMOST_OP_START_RESULT, 0x0005, 0x09);
    oem_poly(0x0005, 20, 20);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_LINE_COLOR, VMOST_OP_SET,          0x0005, 0x0B);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_FILL_COLOR, VMOST_OP_START_RESULT, 0x0005, 0x0B);
    oem_poly(0x0005, 30, 30);
    oem_switch_vis(0x0006, 0x0005);
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 1);
    vmostMostPacketizerFlush(0x0101, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_TERMINAL_INTERFACE, 0);

    assert(g_hw[0x0005].poly_count == 3);
    assert(g_hw[0x0005].poly_lc[0] == 0x0B && g_hw[0x0005].poly_fc[0] == 0x0B); /* ORANGE outer frame! */
    assert(g_hw[0x0005].lw == 1 && g_hw[0x0005].fm == 3);
    assert(g_hw[0x0005].poly_lc[2] == 0x0B && g_hw[0x0005].poly_fc[2] == 0x0B);
    assert(g_hw[0x0005].vis == 1 && g_hw[0x0006].vis == 0);
    /* Untouched CarPlay widgets hidden before TopFrame vis=1, while ComingStreet stays visible! */
    assert(g_hw[0x0002].vis == 1);
    assert(g_hw[0x0003].vis == 0 && g_hw[0x0004].vis == 0 && g_hw[0x0009].vis == 0);

    /* Alert #2 clears */
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 0);

    /* Test 3: Consecutive identical camera alert (Alert #3): CarPlay overwrites VRAM with white arrow,
     * and apnnavc skips HUD_DisplayGudingIcon completely -> sends ONLY ComingStreet + TopFrame vis=1! */
    simulate_carplay_overwrite();
    oem_text(0x0002, "Camera 80");
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 1);
    vmostMostPacketizerFlush(0x0101, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_TERMINAL_INTERFACE, 0);

    /* Shim MUST have replayed the full 3-polygon ORANGE camera into 0x0005 & aligned visibility! */
    assert(g_hw[0x0005].poly_count == 3);
    assert(g_hw[0x0005].poly_lc[0] == 0x0B && g_hw[0x0005].poly_fc[0] == 0x0B);
    assert(g_hw[0x0005].poly_lc[1] == 0x09 && g_hw[0x0005].poly_fc[1] == 0x09);
    assert(g_hw[0x0005].poly_lc[2] == 0x0B && g_hw[0x0005].poly_fc[2] == 0x0B);
    assert(g_hw[0x0005].vis == 1 && g_hw[0x0006].vis == 0);
    assert(g_hw[0x0003].vis == 0 && g_hw[0x0004].vis == 0 && g_hw[0x0009].vis == 0);
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 0);

    /* Test 4: Text-only OEM alert (OEM explicitly hides icon1 & icon2) -> MUST NOT replay icon! */
    simulate_carplay_overwrite();
    oem_text(0x0002, "School Zone");
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0005, 0);
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0006, 0);
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 1);
    assert(g_hw[0x0005].vis == 0 && g_hw[0x0006].vis == 0);
    assert(g_hw[0x0002].vis == 1);
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 0);

    /* Test 5: High-priority queue race: TopFrame vis=1 arrives BEFORE ComingStreet 0x0210 ->
     * shim hides stale CarPlay street before vis=1, then immediately unhides it right after late 0x0210! */
    simulate_carplay_overwrite();
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 1);
    assert(g_hw[0x0002].vis == 0);
    oem_text(0x0002, "Late Street");
    assert(g_hw[0x0002].vis == 1);
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 0);

    /* Test 6 (Bug 1): CarPlay had show_street=0 / show_distance=0 (0x0002 & 0x0003 hidden in HUD),
     * apnnavc writes 0x0210 before TopFrame vis=1 and skips 0x0204(w,1) -> shim MUST force vis=1! */
    simulate_carplay_overwrite();
    g_hw[0x0002].vis = 0;
    g_hw[0x0003].vis = 0;
    oem_text(0x0002, "Camera 100");
    oem_text(0x0003, "200");
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 1);
    assert(g_hw[0x0002].vis == 1);
    assert(g_hw[0x0003].vis == 1);
    assert(g_hw[0x0004].vis == 0); /* untouched Unit stays hidden */
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 0);

    /* Test 7 (Bug 2): High-priority TopFrame vis=1 arrives AFTER drawing icon2 (0x0006)
     * but BEFORE 0x020E(0x0005, 0x0006) -> shim MUST show freshly drawn 0x0006, NOT stale 0x0005! */
    simulate_carplay_overwrite();
    g_hw[0x0005].vis = 1;
    g_hw[0x0006].vis = 0;
    assert(g_oem_icon_front == 0x0005);
    oem_text(0x0002, "Camera NewBuf");
    oem_u16(HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS, VMOST_OP_START_RESULT, 0x0006);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_LINE_COLOR, VMOST_OP_SET,          0x0006, 0x0B);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_LINE_WIDTH, VMOST_OP_START_RESULT, 0x0006, 1);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_FILL_MODE,  VMOST_OP_START_RESULT, 0x0006, 3);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_FILL_COLOR, VMOST_OP_START_RESULT, 0x0006, 0x0B);
    oem_poly(0x0006, 15, 15);
    /* TopFrame vis=1 arrives BEFORE 0x020E! */
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 1);
    assert(g_hw[0x0006].vis == 1 && g_hw[0x0005].vis == 0);
    assert(g_oem_icon_front == 0x0006);
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 0);

    /* Test 8 (Bug 3): Prelude TopFrame vis=0 sent between 0x0210 and TopFrame vis=1
     * while !g_topframe_oem_active MUST NOT wipe freshly written ComingStreet! */
    simulate_carplay_overwrite();
    g_hw[0x0002].vis = 0;
    oem_text(0x0002, "Prelude Street");
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 0); /* prelude vis=0 */
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 1);
    assert(g_hw[0x0002].vis == 1);
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 0);

    /* Test 9 (Bug 4): 0x020E(TopFrame2, TopFrame) runs the same TopFrame show guard,
     * AND LaneGuidance 0x020E(lane2, lane1) enforces double-buffer visibility alignment! */
    simulate_carplay_overwrite();
    g_hw[0x0002].vis = 0;
    g_hw[0x0009].vis = 0;
    g_hw[0x000a].vis = 1;
    oem_text(0x0002, "Switched Frame");
    oem_switch_vis(0x000b, 0x0001); /* TopFrame2 -> TopFrame */
    assert(g_hw[0x0002].vis == 1);
    assert(g_hw[0x0003].vis == 0 && g_hw[0x0004].vis == 0);
    assert(g_hw[0x0006].vis == 1 && g_hw[0x0005].vis == 0); /* cached snapshot replayed into 0x0006 */
    oem_switch_vis(0x000a, 0x0009); /* Lane2 -> Lane1 */
    assert(g_hw[0x0009].vis == 1 && g_hw[0x000a].vis == 0);
    oem_u16_u8(HUD_FUNC_SET_VISIBILITY, VMOST_OP_START_RESULT, 0x0001, 0);

    /* Test 10 (Bug 6): Oversized icon (> MAX_SNAP_TOTAL_BYTES) sets overflow & preserves prior safe snapshot */
    reset_env();
    learn_factory_layout();
    oem_u16(HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS, VMOST_OP_START_RESULT, 0x0005);
    oem_u16_u8(HUD_FUNC_IMAGE_SET_LINE_COLOR, VMOST_OP_SET, 0x0005, 0x0B);
    oem_poly(0x0005, 1, 1);
    oem_switch_vis(0x0006, 0x0005);
    assert(g_snap.valid == 1 && g_snap.total_bytes < MAX_SNAP_TOTAL_BYTES);
    uint32_t prev_bytes = g_snap.total_bytes;

    /* Feed 20 large polygons (150 bytes each = 3000 bytes > 2048) */
    oem_u16(HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS, VMOST_OP_START_RESULT, 0x0006);
    uint8_t big_poly[150];
    memset(big_poly, 0, sizeof(big_poly));
    wr_be16(big_poly, 0x0006);
    for (int i = 0; i < 20; i++) {
        VMost_Msg_t m = { 0x0101, HUD_FBLOCK_ID, HUD_INST_ID, HUD_FUNC_IMAGE_ADD_POLYGON, 0,
                          VMOST_OP_START_RESULT, sizeof(big_poly), 0, big_poly, 2 };
        vmostMostMsgSend(&m);
    }
    assert(g_rec.overflow == 1);
    oem_switch_vis(0x0005, 0x0006);
    /* Previous safe snapshot remains intact (not overwritten by overflowing one) */
    assert(g_snap.valid == 1 && g_snap.total_bytes == prev_bytes);

    printf("test_apnl6_shim: ALL TESTS PASSED\n");
    return 0;
}
