#define HUD_BRIDGE_HOST_TEST 1

#include "../include/hud_oem_obs.h"
#include "../include/hud_render.h"
#include "../include/iap2_rgd.h"
#include "../include/vmost_api.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>

typedef struct {
    uint32_t total_msgs;
    uint32_t flushes;
    uint32_t set_vis_mutations;
    uint32_t text_mutations;
    uint32_t poly_mutations;
    uint32_t circle_mutations;
    uint32_t remove_all_mutations;
    uint32_t vis0_mask;
    uint16_t last_text_inst;
    uint16_t last_dev_addr;
    uint8_t  last_fblock_id;
    uint8_t  last_inst_id;
    uint16_t last_func_id;
    uint32_t last_op_type;
    uint16_t last_data_len;
    uint32_t last_msg_type;
    uint8_t  last_data[16];
} MockBusStats;

static MockBusStats g_bus;

int vmostConnect(VMost_MsgReceivedCb msg_cb, void *user_data, uint8_t use_glib_mainloop) {
    (void)msg_cb; (void)user_data; (void)use_glib_mainloop;
    return 0;
}
int vmostDisconnect(void) { return 0; }
int vmostFileDescriptorGet(int *fd_out) { if (fd_out) *fd_out = -1; return 0; }
int vmostProcessMessages(void) { return 0; }
int vmostOwnAddrGet(uint16_t *addr_out) { if (addr_out) *addr_out = 0x0100; return 0; }
int vmostMPRGet(uint8_t *mpr_out) { if (mpr_out) *mpr_out = 1; return 0; }
int vmostGetNetworkMasterConfigurationStatus(uint32_t *status_out) { if (status_out) *status_out = 1; return 0; }
int vmostRegisterToEvents(VMost_NetEventCb cb) { (void)cb; return 0; }
int vmostRegisterToEventsExt(VMost_NetEventCbExt cb) { (void)cb; return 0; }
int vmostFblockShadowRegister(uint8_t fblock_id, uint8_t inst_id) { (void)fblock_id; (void)inst_id; return 0; }
int vmostFblockShadowDeregister(uint8_t fblock_id, uint8_t inst_id) { (void)fblock_id; (void)inst_id; return 0; }
int vmostGetRegisteredFblocks(VMost_FBlock_Registration_t *arr, uint32_t *count) {
    (void)arr; if (count) *count = 0; return 0;
}
int vmostGetRegisteredFblockShadows(VMost_FBlock_Registration_t *arr, uint32_t *count) {
    (void)arr; if (count) *count = 0; return 0;
}
const char *vmostErrToString(int err) { (void)err; return "OK"; }
char *vmostMessageToString(const VMost_Msg_t *msg) { (void)msg; return (char *)""; }
int LogDefaultDomainSet(const char *domain) { (void)domain; return 0; }
int LogSetDLTApplicationID(const char *app_id, const char *desc) { (void)app_id; (void)desc; return 0; }

int vmostMostMsgSend(VMost_Msg_t *msg) {
    if (!msg) return -1;
    g_bus.total_msgs++;
    g_bus.last_dev_addr = msg->dev_addr;
    g_bus.last_fblock_id = msg->fblock_id;
    g_bus.last_inst_id = msg->inst_id;
    g_bus.last_func_id = msg->func_id;
    g_bus.last_op_type = msg->op_type;
    g_bus.last_data_len = msg->data_len;
    g_bus.last_msg_type = msg->reserved_14;
    memset(g_bus.last_data, 0, sizeof(g_bus.last_data));
    if (msg->data && msg->data_len > 0) {
        size_t n = msg->data_len > sizeof(g_bus.last_data) ? sizeof(g_bus.last_data) : msg->data_len;
        memcpy(g_bus.last_data, msg->data, n);
    }
    if (msg->fblock_id == HUD_FBLOCK_ID) {
        if (msg->func_id == HUD_FUNC_SET_VISIBILITY) {
            g_bus.set_vis_mutations++;
            if (msg->data && msg->data_len >= 3 && msg->data[2] == 0) {
                uint16_t vi = ((uint16_t)msg->data[0] << 8) | msg->data[1];
                if (vi < 32) g_bus.vis0_mask |= (1u << vi);
            }
        } else if (msg->func_id == HUD_FUNC_TEXTAREA_SET_TEXT) {
            g_bus.text_mutations++;
            if (msg->data && msg->data_len >= 2) {
                g_bus.last_text_inst = ((uint16_t)msg->data[0] << 8) | msg->data[1];
            }
        } else if (msg->func_id == HUD_FUNC_IMAGE_ADD_POLYGON) {
            g_bus.poly_mutations++;
        } else if (msg->func_id == HUD_FUNC_IMAGE_ADD_CIRCLE) {
            g_bus.circle_mutations++;
        } else if (msg->func_id == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS) {
            g_bus.remove_all_mutations++;
        }
    }
    return 0;
}

int vmostMostPacketizerFlush(uint16_t tgt_addr, uint8_t fblock_id, uint8_t inst_id, uint16_t func_id, uint32_t op_type) {
    (void)tgt_addr; (void)fblock_id; (void)inst_id; (void)func_id; (void)op_type;
    g_bus.flushes++;
    return 0;
}

#include <sys/socket.h>
#ifndef SOCK_NONBLOCK
#define SOCK_NONBLOCK 0
#endif

#include "../src/hud_bridge.c"

static uint32_t display_mutations(const MockBusStats *b) {
    return b->set_vis_mutations + b->text_mutations + b->poly_mutations +
           b->circle_mutations + b->remove_all_mutations;
}

static void emit_hw_ack(uint16_t func_id, uint16_t inst_id) {
    uint8_t pay[2] = { (uint8_t)(inst_id >> 8), (uint8_t)(inst_id & 0xFF) };
    VMost_Msg_t m;
    memset(&m, 0, sizeof(m));
    m.dev_addr = 0x0101;
    m.fblock_id = HUD_FBLOCK_ID;
    m.inst_id = HUD_INST_ID;
    m.func_id = func_id;
    m.op_type = 0x0D;
    m.data_len = sizeof(pay);
    m.data = pay;
    on_most_msg(&m, NULL);
}

static void setup_open_session(uint64_t t_ms) {
    memset(&g_hud, 0, sizeof(g_hud));
    memset(&g_bus, 0, sizeof(g_bus));
    g_test_now_ms = t_ms;
    g_hud.open = 1;
    g_hud.dev = 0x0101;
    g_hud.frame_id = 0x0001;
    g_hud.dist_id = 0x0003;
    g_hud.unit_id = 0x0004;
    g_hud.street_id = 0x0002;
    g_hud.icon1_id = 0x0005;
    g_hud.icon2_id = 0x0006;
    g_hud.icon_front = 0x0005;
    g_hud_opening = 0;
}

static HudRenderFrame make_frame(uint32_t hash, const char *dist) {
    HudRenderFrame f;
    memset(&f, 0, sizeof(f));
    f.visible = 1;
    f.content_hash = hash;
    f.icon_hash = 0x1111u;
    f.lane_hash = 0x2222u;
    snprintf(f.dist_text, sizeof(f.dist_text), "%s", dist);
    snprintf(f.unit_text, sizeof(f.unit_text), "m");
    snprintf(f.street_text, sizeof(f.street_text), "坂李大道");
    f.icon_poly_count = 1;
    f.icon_polys[0].kind = HUD_CMD_POLYGON;
    f.icon_polys[0].color = HUD_COLOR_WHITE;
    f.icon_polys[0].line_width = 1;
    f.icon_polys[0].fill_mode = 3;
    f.icon_polys[0].fill_color = HUD_COLOR_WHITE;
    f.icon_polys[0].poly_mode = HUD_POLY_FILL;
    f.icon_polys[0].num_pts = 3;
    f.icon_polys[0].xy[0] = 60; f.icon_polys[0].xy[1] = 10;
    f.icon_polys[0].xy[2] = 70; f.icon_polys[0].xy[3] = 30;
    f.icon_polys[0].xy[4] = 50; f.icon_polys[0].xy[5] = 30;
    return f;
}

static void test_stream_only(void) {
    int out[2], phone[2];
    assert(pipe(out) == 0 && socketpair(AF_UNIX, SOCK_STREAM, 0, phone) == 0);
    fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    assert(saved >= 0 && dup2(out[1], STDOUT_FILENO) >= 0);
    close(out[1]);
    bridge_log("offline");
    assert(g_log_ring_len > 0);
    g_log_clients[0] = phone[0];
    bridge_log("online");
    event_log("example");
    close(phone[0]);
    g_log_clients[0] = -1;
    char bytes[512] = {0};
    assert(recv(phone[1], bytes, sizeof(bytes) - 1, MSG_WAITALL) > 0);
    close(phone[1]);
    assert(strstr(bytes, "[BRIDGE]") && strstr(bytes, "online") && strstr(bytes, "[EVENT]") && strstr(bytes, "example"));
    fflush(stdout);
    assert(dup2(saved, STDOUT_FILENO) >= 0);
    close(saved);
    assert(read(out[0], bytes, sizeof(bytes)) == 0);
    close(out[0]);
}

int main(void) {
    test_stream_only();

    /* Case 1: Initial render, delta-only distance tick, and zero idle forced redraws */
    memset(&g_oem, 0, sizeof(g_oem));
    g_oem.obs_fd = -1;
    setup_open_session(1000);

    HudRenderFrame f1 = make_frame(100, "500");
    hud_bridge_tick_active(-1, &f1, 1, 1050);
    assert(g_hud.last_hash == 100);
    assert(strcmp(g_hud.last_dist, "500") == 0);
    uint32_t after_init = display_mutations(&g_bus);

    /* Distance tick sends ONLY dist text (no SetVisibility spam, no icon redraw) */
    HudRenderFrame f2 = make_frame(101, "450");
    uint32_t vis_before = g_bus.set_vis_mutations;
    hud_bridge_tick_active(-1, &f2, 1, 2050);
    assert(g_bus.set_vis_mutations == vis_before);
    assert(display_mutations(&g_bus) == after_init + 1);
    assert(strcmp(g_hud.last_dist, "450") == 0);

    /* 60 seconds idle -> ZERO forced redraws */
    uint32_t after_delta = display_mutations(&g_bus);
    for (uint64_t t = 3000; t <= 63000; t += 3000) {
        g_test_now_ms = t;
        hud_bridge_tick_active(-1, &f2, 0, t);
    }
    assert(display_mutations(&g_bus) == after_delta);

    /* Case 2: apnl6 TopFrame2 speed-camera yield, hold, swap, and exact clearance */
    HudOemEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.magic[0] = HUD_OEM_MAGIC_0;
    ev.magic[1] = HUD_OEM_MAGIC_1;
    ev.kind = HUD_OEM_EV_SET_VIS;
    ev.val = 1;
    ev.func_id = HUD_FUNC_SET_VISIBILITY;
    ev.obj_inst = 0x0042;
    ev.op_type = VMOST_OP_START_RESULT;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 1);
    assert(display_mutations(&g_bus) == after_delta + 1); /* single frame_id hide */
    uint32_t after_yield = display_mutations(&g_bus);

    /* Guidance changes + 30s pass while OEM TopFrame2 is active -> ZERO mutations */
    HudRenderFrame f3 = make_frame(102, "120");
    for (uint64_t t = 65000; t <= 95000; t += 2000) {
        g_test_now_ms = t;
        hud_bridge_tick_active(-1, &f3, 1, t);
    }
    assert(display_mutations(&g_bus) == after_yield);

    /* Unrelated vis=0 (0x0099) must NOT clear hold */
    ev.obj_inst = 0x0099;
    ev.val = 0;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 1);
    hud_bridge_tick_active(-1, &f3, 1, 96000);
    assert(display_mutations(&g_bus) == after_yield);

    /* 0x020E swap 0x0042 -> 0x0043, then vis=0 on 0x0043 -> clears hold & restores latest frame once */
    ev.kind = HUD_OEM_EV_SWITCH_VIS;
    ev.obj_inst = 0x0042;
    ev.extra_inst = 0x0043;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 1);

    ev.kind = HUD_OEM_EV_SET_VIS;
    ev.obj_inst = 0x0043;
    ev.extra_inst = 0;
    ev.val = 0;
    g_test_now_ms = 96500;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 0);
    assert(g_hud.need_full_restore == 1);
    assert(g_hud.oem_wait_ack == 1);
    assert(g_hud.oem_wait_func == HUD_FUNC_SET_VISIBILITY);
    assert(g_hud.oem_wait_inst == 0x0043);
    assert(g_hud.oem_wait_deadline_ms == 96500 + HUD_OEM_ACK_TIMEOUT_MS);

    /* Before HW ack arrives -> must NOT race apnl6's buffered vis=0 flush */
    g_test_now_ms = 96530;
    hud_bridge_tick_active(-1, &f3, 0, 96530);
    assert(display_mutations(&g_bus) == after_yield);
    assert(g_hud.oem_wait_ack == 1);

    /* HW broadcasts 0x0204 op=0x0D for 0x0043 -> clears wait and schedules 60ms coalesce restore */
    g_test_now_ms = 96540;
    emit_hw_ack(HUD_FUNC_SET_VISIBILITY, 0x0043);
    assert(g_hud.oem_wait_ack == 0);
    assert(g_hud.restore_at_ms == 96540 + HUD_OEM_ACK_COALESCE_MS);

    g_test_now_ms = 96610;
    hud_bridge_tick_active(-1, &f3, 0, 96610);
    uint32_t after_ack_restore = display_mutations(&g_bus);
    assert(after_ack_restore > after_yield);
    assert(strcmp(g_hud.last_dist, "120") == 0);
    assert(g_hud.need_full_restore == 0);

    /* 5s later -> ZERO redundant second-pass mutations */
    g_test_now_ms = 101610;
    hud_bridge_tick_active(-1, &f3, 0, 101610);
    assert(display_mutations(&g_bus) == after_ack_restore);

    /* Case 3: OEM hold survives session close, and 0x0203 release clears it */
    ev.kind = HUD_OEM_EV_SET_VIS;
    ev.obj_inst = 0x0050;
    ev.val = 1;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 1);
    hud_session_close(-1);
    assert(g_hud.open == 0);
    assert(hud_oem_is_active() == 1);

    ev.kind = HUD_OEM_EV_RELEASE;
    ev.obj_inst = 0x0050;
    ev.val = 0;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 0);

    /* Case 4: Unrelated FBlock messages do not pollute log ring */
    size_t before_unrelated = g_log_ring_head;
    uint8_t spy_payload[4] = { 0x11, 0x22, 0x33, 0x44 };
    VMost_Msg_t spy_m;
    memset(&spy_m, 0, sizeof(spy_m));
    spy_m.fblock_id = 0xF1;
    spy_m.inst_id = 0x10;
    spy_m.func_id = 0x0401;
    spy_m.op_type = VMOST_OP_STATUS;
    spy_m.data_len = 4;
    spy_m.data = spy_payload;
    for (int i = 0; i < 8; i++) {
        on_most_msg(&spy_m, NULL);
    }
    assert(g_log_ring_head == before_unrelated);

    /* Case 5: HUD dev_addr discovery falls back to 0x0101 and learns non-0x0101 replies */
    g_discovered_hud_dev = 0;
    assert(discover_hud_dev(-1) == 0x0101);

    uint8_t fkt_payload[2] = { 0x00, 0x32 };
    VMost_Msg_t fkt_reply;
    memset(&fkt_reply, 0, sizeof(fkt_reply));
    fkt_reply.dev_addr = 0x0104;
    fkt_reply.fblock_id = HUD_FBLOCK_ID;
    fkt_reply.inst_id = HUD_INST_ID;
    fkt_reply.func_id = 0x0000;
    fkt_reply.op_type = VMOST_OP_STATUS;
    fkt_reply.data_len = sizeof(fkt_payload);
    fkt_reply.data = fkt_payload;
    on_most_msg(&fkt_reply, NULL);
    assert(discover_hud_dev(-1) == 0x0104);
    assert(g_hud_error_seen == 0);

    /* Case 6: MHP open uses factory apnl6 wire format (0x0100, 0xF1/0x05, func=0x0000, op=0x0C) */
    assert(send_mhp_open(0x0101) == 0);
    assert(g_bus.last_dev_addr == 0x0100);
    assert(g_bus.last_fblock_id == 0xF1);
    assert(g_bus.last_inst_id == 0x05);
    assert(g_bus.last_func_id == 0x0000);
    assert(g_bus.last_op_type == VMOST_OP_STATUS);
    assert(g_bus.last_msg_type == 0);
    assert(g_bus.last_data_len == 7);
    static const uint8_t expected_mhp[7] = { 0x01, 0x01, 0x82, 0x00, 0x03, 0x00, 0x00 };
    assert(memcmp(g_bus.last_data, expected_mhp, 7) == 0);

    /* Verify 0xF1/0x06 ConnectResultSts (func=0x0000) and TxConActiveSts (func=0x0004) set g_mhp_ready */
    uint8_t mhp_sts[8] = { 0x00, 0x01, 0x01, 0x82, 0x00, 0x03, 0x00, 0x00 };
    VMost_Msg_t mhp_rx;
    memset(&mhp_rx, 0, sizeof(mhp_rx));
    mhp_rx.dev_addr = 0x0100;
    mhp_rx.fblock_id = 0xF1;
    mhp_rx.inst_id = 0x06;
    mhp_rx.op_type = VMOST_OP_STATUS;
    mhp_rx.data_len = sizeof(mhp_sts);
    mhp_rx.data = mhp_sts;

    g_mhp_ready = 0;
    mhp_rx.func_id = 0x0000;
    on_most_msg(&mhp_rx, NULL);
    assert(g_mhp_ready == 1);

    g_mhp_ready = 0;
    mhp_rx.func_id = 0x0004;
    on_most_msg(&mhp_rx, NULL);
    assert(g_mhp_ready == 1);

    /* Case 7: CREATE_INSTANCE TextArea type and FRAME_ADD_ITEM (0x022B) match factory apnnavc */
    assert(HUD_TYPE_TEXTAREA == 0x01);
    assert(send_hud_create(0x0101, H_DIST, HUD_TYPE_TEXTAREA, 0x00, "Distance") == 0);
    assert(g_bus.last_func_id == HUD_FUNC_CREATE_INSTANCE);
    assert(g_bus.last_op_type == VMOST_OP_START_RES_ACK);
    assert(g_bus.last_msg_type == 2);
    assert(g_bus.last_data[0] == 0x00 && g_bus.last_data[1] == H_DIST);
    assert(g_bus.last_data[2] == 0x01 && g_bus.last_data[3] == 0x00);

    assert(send_hud_add_item(0x0101, 0x0001, 0x0002, 0x00, HUD_FRAME_ROLE_COMING_STREET) == 0);
    assert(g_bus.last_dev_addr == 0x0101);
    assert(g_bus.last_fblock_id == HUD_FBLOCK_ID);
    assert(g_bus.last_inst_id == HUD_INST_ID);
    assert(g_bus.last_func_id == HUD_FUNC_FRAME_ADD_ITEM);
    assert(g_bus.last_op_type == VMOST_OP_START_RES_ACK);
    assert(g_bus.last_msg_type == 2);
    assert(g_bus.last_data_len == 7);
    static const uint8_t expected_add_street[7] = { 0x00, 0x01, 0x00, 0x02, 0x00, 0x00, 0x03 };
    assert(memcmp(g_bus.last_data, expected_add_street, 7) == 0);

    assert(send_hud_add_item(0x0101, 0x0001, 0x0005, 0x00, HUD_FRAME_ROLE_IMAGE) == 0);
    static const uint8_t expected_add_icon[7] = { 0x00, 0x01, 0x00, 0x05, 0x00, 0x00, 0x04 };
    assert(memcmp(g_bus.last_data, expected_add_icon, 7) == 0);

    /* Case 8: Draw & visibility commands use factory apnnavc op_type=0x08 (VMOST_OP_START_RESULT) */
    assert(send_hud_set_vis(0x0101, 0x0001, 1) == 0);
    assert(g_bus.last_func_id == HUD_FUNC_SET_VISIBILITY && g_bus.last_op_type == VMOST_OP_START_RESULT);
    assert(send_hud_switch_vis(0x0101, 0x0005, 0x0006) == 0);
    assert(g_bus.last_func_id == HUD_FUNC_SWITCH_VISIBILITY && g_bus.last_op_type == VMOST_OP_START_RESULT);
    HudPolygonCmd poly = f1.icon_polys[0];
    assert(send_hud_polygon(0x0101, 0x0005, &poly) == 0);
    assert(g_bus.last_func_id == HUD_FUNC_IMAGE_ADD_POLYGON && g_bus.last_op_type == VMOST_OP_START_RESULT);
    HudPolygonCmd circ;
    memset(&circ, 0, sizeof(circ));
    circ.kind = HUD_CMD_CIRCLE;
    circ.circle_type = HUD_CIRCLE_ARC;
    circ.cx = 60; circ.cy = 34; circ.radius = 15;
    circ.start_01deg = 0; circ.end_01deg = 1800;
    assert(send_hud_circle(0x0101, 0x0005, &circ) == 0);
    assert(g_bus.last_func_id == HUD_FUNC_IMAGE_ADD_CIRCLE && g_bus.last_op_type == VMOST_OP_START_RESULT);
    draw_poly_list(0x0101, 0x0005, &poly, 1);
    assert(g_bus.last_func_id == HUD_FUNC_IMAGE_ADD_POLYGON && g_bus.last_op_type == VMOST_OP_START_RESULT);

    /* Case 9: Optional-widget 0x0F Error during g_hud_opening must NOT latch g_hud_error_seen */
    setup_open_session(100000);
    g_hud_opening = 1;
    g_hud_error_seen = 0;
    g_hud_err_streak = 0;
    uint8_t err_pay[2] = { 0x41, 0x01 };
    VMost_Msg_t err_msg;
    memset(&err_msg, 0, sizeof(err_msg));
    err_msg.dev_addr = 0x0101;
    err_msg.fblock_id = HUD_FBLOCK_ID;
    err_msg.inst_id = HUD_INST_ID;
    err_msg.func_id = HUD_FUNC_CREATE_INSTANCE;
    err_msg.op_type = VMOST_OP_ERROR;
    err_msg.data_len = sizeof(err_pay);
    err_msg.data = err_pay;
    on_most_msg(&err_msg, NULL);
    assert(g_hud_error_seen == 0);
    /* Once open completes, fatal error DOES latch g_hud_error_seen */
    g_hud_opening = 0;
    on_most_msg(&err_msg, NULL);
    assert(g_hud_error_seen == 1);
    g_hud_error_seen = 0;
    g_hud_err_streak = 0;

    /* Case 10: 0x020E SWITCH_VIS handles 0 -> OEM (yield) and OEM -> 0 (clear + restore) */
    memset(&g_oem, 0, sizeof(g_oem));
    g_oem.obs_fd = -1;
    setup_open_session(110000);
    ev.kind = HUD_OEM_EV_SWITCH_VIS;
    ev.func_id = HUD_FUNC_SWITCH_VISIBILITY;
    ev.obj_inst = 0;
    ev.extra_inst = 0x0060;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 1);
    assert(g_bus.set_vis_mutations == 1);
    assert(g_hud.need_full_restore == 1);
    g_hud.need_full_restore = 0;
    ev.obj_inst = 0x0060;
    ev.extra_inst = 0;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 0);
    assert(g_hud.need_full_restore == 1);

    /* Case 11: Shared TopFrame (0x0001) events from apnl6 must NEVER be ignored */
    memset(&g_oem, 0, sizeof(g_oem));
    g_oem.obs_fd = -1;
    setup_open_session(120000);
    hud_bridge_tick_active(-1, &f1, 1, 120050);
    assert(g_hud.need_full_restore == 0);
    uint32_t mut_before_shared = display_mutations(&g_bus);

    /* 11a: apnl6 hides shared TopFrame 0x0001 while our own 0x0204 ack is still in-flight */
    assert(g_hud.inflight_vis[H_FRAME] == 1);
    memset(&ev, 0, sizeof(ev));
    ev.magic[0] = HUD_OEM_MAGIC_0;
    ev.magic[1] = HUD_OEM_MAGIC_1;
    ev.kind = HUD_OEM_EV_SET_VIS;
    ev.func_id = HUD_FUNC_SET_VISIBILITY;
    ev.obj_inst = g_hud.frame_id;
    ev.val = 0;
    g_test_now_ms = 120060;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 0);
    assert(g_hud.need_full_restore == 1);
    assert(g_hud.oem_wait_ack == 1);
    /* First 0x0204 ack is OUR OWN in-flight ack -> consumed without firing premature restore */
    g_test_now_ms = 120080;
    emit_hw_ack(HUD_FUNC_SET_VISIBILITY, g_hud.frame_id);
    assert(g_hud.inflight_vis[H_FRAME] == 0);
    assert(g_hud.oem_wait_ack == 1);
    hud_bridge_tick_active(-1, &f1, 0, 120100);
    assert(display_mutations(&g_bus) == mut_before_shared);
    /* Second 0x0204 ack is apnl6's vis=0 execution ack -> triggers clean single restore */
    g_test_now_ms = 120120;
    emit_hw_ack(HUD_FUNC_SET_VISIBILITY, g_hud.frame_id);
    assert(g_hud.oem_wait_ack == 0);
    g_test_now_ms = 120200;
    hud_bridge_tick_active(-1, &f1, 0, 120200);
    assert(display_mutations(&g_bus) > mut_before_shared);
    assert(g_hud.need_full_restore == 0);

    /* 11b: apnl6 shows shared TopFrame 0x0001 -> yields WITHOUT hiding 0x0001 (hides stale CarPlay children), then restores on vis=0 */
    g_bus.vis0_mask = 0;
    ev.val = 1;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 1);
    assert((g_bus.vis0_mask & (1u << g_hud.frame_id)) == 0);
    assert((g_bus.vis0_mask & (1u << g_hud.dist_id)) != 0);
    assert(g_hud.need_full_restore == 1);
    ev.val = 0;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 0);
    assert(g_hud.need_full_restore == 1);
    g_hud.need_full_restore = 0;

    /* 11c: apnl6 switches shared TopFrame 0x0001 off via 0x020e while not in yield -> schedules restore */
    memset(&ev, 0, sizeof(ev));
    ev.magic[0] = HUD_OEM_MAGIC_0;
    ev.magic[1] = HUD_OEM_MAGIC_1;
    ev.kind = HUD_OEM_EV_SWITCH_VIS;
    ev.func_id = HUD_FUNC_SWITCH_VISIBILITY;
    ev.obj_inst = g_hud.frame_id;
    ev.extra_inst = 0;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 0);
    assert(g_hud.need_full_restore == 1);

    /* Case 12: Quick cancel + restart (rs=1 -> 0 -> 3 -> 1) within debounce forces full restore even on identical hash */
    memset(&g_oem, 0, sizeof(g_oem));
    g_oem.obs_fd = -1;
    setup_open_session(130000);
    hud_bridge_tick_active(-1, &f1, 1, 130050);
    assert(g_hud.need_full_restore == 0);
    uint32_t mut_before_restart = display_mutations(&g_bus);

    RgdState rst;
    rgd_state_init(&rst);
    uint8_t pkt_rs1[] = { 0x40, 0x40, 0x00, 0x0B, 0x52, 0x01, 0x00, 0x05, 0x00, 0x01, 0x01 };
    uint8_t pkt_rs0[] = { 0x40, 0x40, 0x00, 0x0B, 0x52, 0x01, 0x00, 0x05, 0x00, 0x01, 0x00 };
    uint8_t pkt_rs3[] = { 0x40, 0x40, 0x00, 0x0B, 0x52, 0x01, 0x00, 0x05, 0x00, 0x01, 0x03 };
    assert(hud_bridge_ingest_rgd(&rst, pkt_rs1, sizeof(pkt_rs1), 130100) == 1);
    assert(g_hud.need_full_restore == 1); /* 0 -> 1 */
    g_hud.need_full_restore = 0;
    assert(hud_bridge_ingest_rgd(&rst, pkt_rs1, sizeof(pkt_rs1), 130200) == 1);
    assert(g_hud.need_full_restore == 0); /* 1 -> 1 must not force redraw */
    assert(hud_bridge_ingest_rgd(&rst, pkt_rs0, sizeof(pkt_rs0), 130500) == 1);
    assert(g_hud.need_full_restore == 0);
    assert(hud_bridge_ingest_rgd(&rst, pkt_rs3, sizeof(pkt_rs3), 131500) == 1);
    assert(g_hud.need_full_restore == 0);
    assert(hud_bridge_ingest_rgd(&rst, pkt_rs1, sizeof(pkt_rs1), 131800) == 1);
    assert(g_hud.need_full_restore == 1); /* 3 -> 1 forces full restore */
    hud_bridge_tick_active(-1, &f1, 1, 131850);
    assert(display_mutations(&g_bus) > mut_before_restart);

    /* Case 13: EXTERNAL CREATE colliding with active session inst schedules full restore */
    setup_open_session(140000);
    hud_bridge_tick_active(-1, &f1, 1, 140050);
    assert(g_hud.need_full_restore == 0);
    uint8_t ext_other[4] = { 0x00, 112, 0x00, 0x0b };
    VMost_Msg_t ext_m;
    memset(&ext_m, 0, sizeof(ext_m));
    ext_m.dev_addr = 0x0101;
    ext_m.fblock_id = HUD_FBLOCK_ID;
    ext_m.inst_id = HUD_INST_ID;
    ext_m.func_id = HUD_FUNC_CREATE_INSTANCE;
    ext_m.op_type = 0x0D;
    ext_m.data_len = sizeof(ext_other);
    ext_m.data = ext_other;
    on_most_msg(&ext_m, NULL);
    assert(g_hud.need_full_restore == 0);
    uint8_t ext_coll[4] = { 0x00, 106, 0x00, 0x06 };
    ext_m.data = ext_coll;
    on_most_msg(&ext_m, NULL);
    assert(g_hud.need_full_restore == 1);
    assert(g_hud.oem_wait_ack == 0);
    assert(g_hud.restore_at_ms == 140000 + HUD_OEM_EXT_CREATE_COALESCE_MS);

    /* Case 14: HUD_OEM_EV_CHILD_TOUCH burst waits for last widget HW ack, and falls back on timeout */
    memset(&g_oem, 0, sizeof(g_oem));
    g_oem.obs_fd = -1;
    setup_open_session(150000);
    hud_bridge_tick_active(-1, &f1, 1, 150050);
    /* Drain self in-flight acks from initial render */
    g_test_now_ms = 155000;
    assert(g_hud.need_full_restore == 0);
    memset(&ev, 0, sizeof(ev));
    ev.magic[0] = HUD_OEM_MAGIC_0;
    ev.magic[1] = HUD_OEM_MAGIC_1;
    ev.kind = HUD_OEM_EV_CHILD_TOUCH;
    ev.func_id = HUD_FUNC_TEXTAREA_SET_TEXT;
    ev.obj_inst = 0x000c; /* TopFrame2 child, not ours */
    hud_oem_handle_event(-1, &ev);
    assert(g_hud.need_full_restore == 0);

    /* Burst: street (0x0210) then icon2 (0x0220) -> waits for last (icon2 0x0220) */
    ev.obj_inst = g_hud.street_id;
    hud_oem_handle_event(-1, &ev);
    ev.func_id = HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS;
    ev.obj_inst = g_hud.icon2_id;
    hud_oem_handle_event(-1, &ev);
    assert(g_hud.oem_wait_ack == 1);
    assert(g_hud.oem_wait_func == HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS);
    assert(g_hud.oem_wait_inst == g_hud.icon2_id);

    /* Earlier street ack does NOT trigger early restore */
    uint32_t mut_before_child = display_mutations(&g_bus);
    emit_hw_ack(HUD_FUNC_TEXTAREA_SET_TEXT, g_hud.street_id);
    assert(g_hud.oem_wait_ack == 1);
    hud_bridge_tick_active(-1, &f1, 0, 155050);
    assert(display_mutations(&g_bus) == mut_before_child);

    /* Last widget ack (0x0220) waits 200ms coalesce so an upcoming OEM TopFrame vis=1 yield can cancel cleanly */
    g_test_now_ms = 155100;
    emit_hw_ack(HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS, g_hud.icon2_id);
    assert(g_hud.oem_wait_ack == 0);
    assert(g_hud.restore_at_ms == 155100 + HUD_OEM_CHILD_TOUCH_COALESCE_MS);
    g_test_now_ms = 155180; /* 80ms later: still coalescing, does not race apnl6's draw->vis=1 gap */
    hud_bridge_tick_active(-1, &f1, 0, 155180);
    assert(display_mutations(&g_bus) == mut_before_child);
    g_test_now_ms = 155310;
    hud_bridge_tick_active(-1, &f1, 0, 155310);
    uint32_t mut_after_child = display_mutations(&g_bus);
    assert(mut_after_child > mut_before_child);

    /* Case 14b: Lost HW ack falls back cleanly after 1500ms safety timeout */
    g_test_now_ms = 160000;
    ev.func_id = HUD_FUNC_TEXTAREA_SET_TEXT;
    ev.obj_inst = g_hud.street_id;
    hud_oem_handle_event(-1, &ev);
    assert(g_hud.oem_wait_ack == 1);
    g_test_now_ms = 161200;
    hud_bridge_tick_active(-1, &f1, 0, 161200);
    assert(display_mutations(&g_bus) == mut_after_child);
    g_test_now_ms = 161500;
    hud_bridge_tick_active(-1, &f1, 0, 161500);
    uint32_t mut_after_timeout = display_mutations(&g_bus);
    assert(mut_after_timeout > mut_after_child);
    assert(g_hud.oem_wait_ack == 0);
    assert(g_hud.need_full_restore == 0);

    /* Case 14c: Forwarded HUD_OEM_EV_HW_ACK from apnl6_shim triggers fast 60ms restore */
    g_test_now_ms = 165000;
    ev.kind = HUD_OEM_EV_CHILD_TOUCH;
    ev.func_id = HUD_FUNC_SET_VISIBILITY;
    ev.obj_inst = g_hud.street_id;
    hud_oem_handle_event(-1, &ev);
    assert(g_hud.oem_wait_ack == 1);

    g_test_now_ms = 165030;
    HudOemEvent ack_ev;
    memset(&ack_ev, 0, sizeof(ack_ev));
    ack_ev.magic[0] = HUD_OEM_MAGIC_0;
    ack_ev.magic[1] = HUD_OEM_MAGIC_1;
    ack_ev.kind = HUD_OEM_EV_HW_ACK;
    ack_ev.func_id = HUD_FUNC_SET_VISIBILITY;
    ack_ev.obj_inst = 0; /* payload-less ResultAck matches by func_id */
    ack_ev.op_type = 0x0D;
    hud_oem_handle_event(-1, &ack_ev);
    assert(g_hud.oem_wait_ack == 0);
    assert(g_hud.restore_at_ms == 165030 + HUD_OEM_ACK_COALESCE_MS);
    g_test_now_ms = 165100;
    hud_bridge_tick_active(-1, &f1, 0, 165100);
    assert(display_mutations(&g_bus) > mut_after_timeout);
    assert(g_hud.need_full_restore == 0);

    /* Case 15: Street change self-heals TopFrame visibility while distance-only tick does not */
    memset(&g_oem, 0, sizeof(g_oem));
    g_oem.obs_fd = -1;
    setup_open_session(170000);
    hud_bridge_tick_active(-1, &f1, 1, 170050);
    uint32_t vis_after_first = g_bus.set_vis_mutations;
    HudRenderFrame f_dist = make_frame(201, "400");
    hud_bridge_tick_active(-1, &f_dist, 1, 171050);
    assert(g_bus.set_vis_mutations == vis_after_first);
    HudRenderFrame f_street = make_frame(202, "350");
    snprintf(f_street.street_text, sizeof(f_street.street_text), "进入 宝吉路");
    hud_bridge_tick_active(-1, &f_street, 1, 172050);
    assert(g_bus.set_vis_mutations > vis_after_first);

    /* Case 16: Shared TopFrame (0x0001) OEM yield hides stale CarPlay dist/unit/lane & unused icon buffer,
     * while preserving TopFrame (0x0001) and the OEM-written street (0x0002) + active OEM icon (0x0005 or 0x0006). */
    memset(&g_oem, 0, sizeof(g_oem));
    g_oem.obs_fd = -1;
    setup_open_session(180000);
    g_hud.lane1_id = 0x0009;
    g_hud.lane2_id = 0x000a;
    hud_bridge_tick_active(-1, &f1, 1, 180050);

    /* Alert #1: apnl6 writes street (0x0002) and clears/draws icon1 (0x0005), then shows TopFrame (0x0001) */
    g_test_now_ms = 185000;
    memset(&ev, 0, sizeof(ev));
    ev.magic[0] = HUD_OEM_MAGIC_0;
    ev.magic[1] = HUD_OEM_MAGIC_1;
    ev.kind = HUD_OEM_EV_CHILD_TOUCH;
    ev.func_id = HUD_FUNC_TEXTAREA_SET_TEXT;
    ev.obj_inst = g_hud.street_id;
    hud_oem_handle_event(-1, &ev);

    g_test_now_ms = 185010;
    ev.func_id = HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS;
    ev.obj_inst = g_hud.icon1_id;
    hud_oem_handle_event(-1, &ev);

    g_bus.vis0_mask = 0;
    g_test_now_ms = 185050;
    ev.kind = HUD_OEM_EV_SET_VIS;
    ev.func_id = HUD_FUNC_SET_VISIBILITY;
    ev.obj_inst = g_hud.frame_id;
    ev.val = 1;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 1);
    assert((g_bus.vis0_mask & (1u << g_hud.frame_id)) == 0);   /* TopFrame kept visible for OEM */
    assert((g_bus.vis0_mask & (1u << g_hud.street_id)) == 0);  /* OEM street text kept visible */
    assert((g_bus.vis0_mask & (1u << g_hud.icon1_id)) == 0);   /* OEM icon1 kept visible */
    assert((g_bus.vis0_mask & (1u << g_hud.dist_id)) != 0);    /* CarPlay dist hidden */
    assert((g_bus.vis0_mask & (1u << g_hud.unit_id)) != 0);    /* CarPlay unit hidden */
    assert((g_bus.vis0_mask & (1u << g_hud.icon2_id)) != 0);   /* CarPlay unused icon2 hidden */
    assert((g_bus.vis0_mask & (1u << g_hud.lane1_id)) != 0);   /* CarPlay lane1 hidden */
    assert((g_bus.vis0_mask & (1u << g_hud.lane2_id)) != 0);   /* CarPlay lane2 hidden */

    /* Clear Alert #1 -> resets touch memory */
    g_test_now_ms = 186000;
    ev.val = 0;
    hud_oem_handle_event(-1, &ev);
    assert(hud_oem_is_active() == 0);

    /* Alert #2: apnl6 uses alternate icon2 (0x0006) + street (0x0002) -> must hide icon1 (0x0005) and keep icon2 */
    g_test_now_ms = 186500;
    ev.kind = HUD_OEM_EV_CHILD_TOUCH;
    ev.func_id = HUD_FUNC_TEXTAREA_SET_TEXT;
    ev.obj_inst = g_hud.street_id;
    hud_oem_handle_event(-1, &ev);
    ev.func_id = HUD_FUNC_IMAGE_REMOVE_ALL_ITEMS;
    ev.obj_inst = g_hud.icon2_id;
    hud_oem_handle_event(-1, &ev);

    g_bus.vis0_mask = 0;
    g_test_now_ms = 186520;
    ev.kind = HUD_OEM_EV_SET_VIS;
    ev.func_id = HUD_FUNC_SET_VISIBILITY;
    ev.obj_inst = g_hud.frame_id;
    ev.val = 1;
    hud_oem_handle_event(-1, &ev);
    assert((g_bus.vis0_mask & (1u << g_hud.icon2_id)) == 0);
    assert((g_bus.vis0_mask & (1u << g_hud.icon1_id)) != 0);
    assert((g_bus.vis0_mask & (1u << g_hud.street_id)) == 0);
    assert((g_bus.vis0_mask & (1u << g_hud.dist_id)) != 0);

    /* Case 17: Control protocol (GET_STATUS, SET, PREVIEW, RESET_HUD, RESET_DEFAULTS) & oem_yield gate */
    hud_config_set_defaults(&g_cfg);
    g_preview_until_ms = 0;
    g_ctl_reset_req = 0;
    memset(&g_oem, 0, sizeof(g_oem));
    g_oem.obs_fd = -1;
    setup_open_session(190000);
    hud_bridge_tick_active(-1, &f1, 1, 190050);
    assert(g_hud.last_hash == f1.content_hash);

    char ctl_resp[768];
    assert(hud_ctl_handle_line("GET_STATUS\n", ctl_resp, sizeof(ctl_resp), 190100) == 0);
    assert(strstr(ctl_resp, "OK ver=0.15.3") != NULL);
    assert(strstr(ctl_resp, "enabled=1") != NULL);
    assert(strstr(ctl_resp, "primary_color=4") != NULL);
    assert(strstr(ctl_resp, "arc_poly_compat=0") != NULL);

    /* Cutout colors 9/10 must be ignored without applying or dirtying session */
    g_hud.need_full_restore = 0;
    assert(hud_ctl_handle_line("SET primary_color=9\n", ctl_resp, sizeof(ctl_resp), 190150) == 0);
    assert(hud_ctl_handle_line("SET primary_color=10\n", ctl_resp, sizeof(ctl_resp), 190160) == 0);
    assert(g_cfg.primary_color == 4);
    assert(g_hud.need_full_restore == 0);

    /* SET updates config, forces full restore, and reflects immediately in status */
    assert(hud_ctl_handle_line("SET primary_color=11 layout_mode=1 show_street=0 oem_yield=0\n",
                               ctl_resp, sizeof(ctl_resp), 190200) == 0);
    assert(g_cfg.primary_color == 11);
    assert(g_cfg.layout_mode == HUD_LAYOUT_SPLIT);
    assert(g_cfg.show_street == 0);
    assert(g_cfg.oem_yield == 0);
    assert(g_hud.need_full_restore == 1);
    assert(g_hud.last_hash == 0);
    assert(strstr(ctl_resp, "primary_color=11") != NULL);
    assert(strstr(ctl_resp, "layout_mode=1") != NULL);

    /* With oem_yield=0, active OEM frame does not suppress CarPlay HUD; re-enabling oem_yield restores hold */
    hud_oem_add_active(0x0002);
    assert(hud_oem_is_active() == 0);
    assert(hud_ctl_handle_line("SET oem_yield=1\n", ctl_resp, sizeof(ctl_resp), 190300) == 0);
    assert(hud_oem_is_active() == 1);
    hud_oem_remove_active(0x0002);

    /* PREVIEW sets bounded deadline and reports remaining seconds */
    assert(hud_ctl_handle_line("PREVIEW 5\n", ctl_resp, sizeof(ctl_resp), 191000) == 0);
    assert(g_preview_until_ms == 196000);
    assert(strstr(ctl_resp, "preview=5") != NULL);
    assert(hud_ctl_handle_line("PREVIEW_STOP\n", ctl_resp, sizeof(ctl_resp), 192000) == 0);
    assert(g_preview_until_ms == 0);

    /* RESET_HUD and RESET_DEFAULTS */
    assert(hud_ctl_handle_line("RESET_HUD\n", ctl_resp, sizeof(ctl_resp), 192100) == 0);
    assert(g_ctl_reset_req == 1);
    assert(hud_ctl_handle_line("RESET_DEFAULTS\n", ctl_resp, sizeof(ctl_resp), 192200) == 0);
    assert(g_cfg.primary_color == 4 && g_cfg.layout_mode == HUD_LAYOUT_COMPOSITE && g_cfg.show_street == 1);
    assert(hud_ctl_handle_line("BOGUS_CMD\n", ctl_resp, sizeof(ctl_resp), 192300) == -1);
    assert(strncmp(ctl_resp, "ERR ", 4) == 0);

    /* Case 18: 0x0C01 CHUDSelection status response cached for GET_STATUS */
    uint8_t c01_pay[2] = { 0x00, 0x1F };
    VMost_Msg_t c01_msg;
    memset(&c01_msg, 0, sizeof(c01_msg));
    c01_msg.dev_addr = 0x0101;
    c01_msg.fblock_id = HUD_FBLOCK_ID;
    c01_msg.inst_id = HUD_INST_ID;
    c01_msg.func_id = HUD_FUNC_HUD_SELECTION;
    c01_msg.op_type = VMOST_OP_STATUS;
    c01_msg.data_len = sizeof(c01_pay);
    c01_msg.data = c01_pay;
    on_most_msg(&c01_msg, NULL);
    assert(hud_ctl_handle_line("GET_STATUS\n", ctl_resp, sizeof(ctl_resp), 192400) == 0);
    assert(strstr(ctl_resp, "c01_ok=1 c01=0x001f") != NULL);

    /* Case 19: hud_ctl_client_send over real AF_UNIX socket (backs --ctl <CMD>) */
    {
        char sock_path[96];
        snprintf(sock_path, sizeof(sock_path), "/tmp/test_hud_ctl_%d.sock", (int)getpid());
        unlink(sock_path);
        int sfd = socket(AF_UNIX, SOCK_STREAM, 0);
        assert(sfd >= 0);
        struct sockaddr_un saddr;
        memset(&saddr, 0, sizeof(saddr));
        saddr.sun_family = AF_UNIX;
        snprintf(saddr.sun_path, sizeof(saddr.sun_path), "%s", sock_path);
        assert(bind(sfd, (struct sockaddr *)&saddr, sizeof(saddr)) == 0);
        assert(listen(sfd, 2) == 0);
        int flags = fcntl(sfd, F_GETFL, 0);
        assert(flags >= 0 && fcntl(sfd, F_SETFL, flags | O_NONBLOCK) == 0);
        g_ctl_listen_fd = sfd;

        /* Connect, let poll_ctl_socket serve GET_STATUS, and verify client receives response */
        int pid = (int)fork();
        assert(pid >= 0);
        if (pid == 0) {
            char c_resp[768];
            int rc_cli = hud_ctl_client_send(sock_path, "GET_STATUS", c_resp, sizeof(c_resp));
            _exit((rc_cli == 0 && strstr(c_resp, "OK ver=0.15.3") != NULL &&
                   strstr(c_resp, "c01_ok=1 c01=0x001f") != NULL) ? 0 : 1);
        }
        int served = 0;
        for (int tries = 0; tries < 200 && !served; tries++) {
            struct pollfd pfd;
            pfd.fd = sfd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            if (poll(&pfd, 1, 10) > 0 && (pfd.revents & POLLIN)) {
                ctl_accept_and_serve(192500);
                served = 1;
            }
        }
        assert(served == 1);
        int status = 0;
        assert(waitpid(pid, &status, 0) == pid);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        g_ctl_listen_fd = -1;
        close(sfd);
        unlink(sock_path);
    }

    printf("test_hud_bridge: ALL TESTS PASSED\n");
    return 0;
}
