/*
 * obd_probe - Read-only Stage 0 dual-channel diagnostic probe for EntryNav2 (MINI F56 B48).
 *
 * Tests BOTH:
 *   Channel A: HSFZ over Ethernet (vbr0 UDP 6811 discovery + TCP 6801)
 *   Channel B: MOST Diagnosis Tunnel (vmostd -> FBlock 0x06 / Inst 0xF0 / Fkt 0x050 / Routine 0x0F0B)
 *
 * STRICTLY READ-ONLY: only issues UDS 0x01, 0x22, 0x19 (0x01/0x02).
 * Never sends 0x14 (clear DTC), 0x10 (session change), 0x2E (write), or any flash/coding command.
 * Never calls vmostDebugFilterOpen().
 */
#define _POSIX_C_SOURCE 200809L
#include "obd_proto.h"
#include "vmost_api.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t g_running = 1;

static void on_sig(int sig) {
    (void)sig;
    g_running = 0;
}

static void sleep_ms(unsigned ms) {
    while (g_running && poll(NULL, 0, (int)ms) < 0 && errno == EINTR) {
    }
}

/* ---------- MOST 0x06/0xF0 Diagnosis Tunnel transport ---------- */
typedef struct {
    int connected;
    int shadow_ok;
    int fd;
    const uint8_t *want;
    size_t want_len;
    uint8_t got[4096];
    int got_len;       /* >0 answer, -2 NRC, -4 busy, 0 none */
    uint8_t got_nrc;
    unsigned pending_count;
    unsigned busy_count;
    unsigned rx_frames;
    uint8_t last_unmatched[32];
    size_t last_unmatched_len;
} MostTunnelCtx;

static void most_on_msg(const VMost_Msg_t *msg, void *user_data) {
    MostTunnelCtx *ctx = (MostTunnelCtx *)user_data;
    const uint8_t *inner = NULL;
    size_t inner_len = 0;
    uint8_t nrc = 0;
    int pr;
    size_t echo;

    if (!ctx || !msg || !ctx->want || msg->fblock_id != OBD_MOST_FBLOCK ||
        msg->func_id != OBD_MOST_FKT || !msg->data || msg->data_len == 0) {
        return;
    }
    ctx->rx_frames++;
    pr = obd_most_parse(msg->data, msg->data_len, &inner, &inner_len, &nrc);
    if (pr == OBD_ERR_NRC) {
        if (nrc == 0x78u) {
            ctx->pending_count++;
            return;
        }
        ctx->got_nrc = nrc;
        ctx->got_len = (nrc == 0x21u) ? OBD_ERR_BUSY : OBD_ERR_NRC;
        return;
    }
    if (pr != 1 || inner_len < 1u) {
        size_t copy_n = msg->data_len < sizeof(ctx->last_unmatched) ? msg->data_len : sizeof(ctx->last_unmatched);
        memcpy(ctx->last_unmatched, msg->data, copy_n);
        ctx->last_unmatched_len = copy_n;
        return;
    }
    if (inner_len >= 3u && inner[0] == 0x7Fu && inner[1] == ctx->want[0]) {
        if (inner[2] == 0x78u) {
            ctx->pending_count++;
            return;
        }
        ctx->got_nrc = inner[2];
        ctx->got_len = (inner[2] == 0x21u) ? OBD_ERR_BUSY : OBD_ERR_NRC;
        return;
    }
    echo = (ctx->want[0] == 0x19u) ? 1u : (ctx->want_len - 1u);
    if (inner[0] != (uint8_t)(ctx->want[0] + 0x40u) || inner_len < 1u + echo ||
        memcmp(inner + 1, ctx->want + 1, echo) != 0 || inner_len > sizeof(ctx->got)) {
        size_t copy_n = inner_len < sizeof(ctx->last_unmatched) ? inner_len : sizeof(ctx->last_unmatched);
        memcpy(ctx->last_unmatched, inner, copy_n);
        ctx->last_unmatched_len = copy_n;
        return;
    }
    memcpy(ctx->got, inner, inner_len);
    ctx->got_len = (int)inner_len;
}

static int most_open(MostTunnelCtx *ctx) {
    int rc;
    uint16_t own = 0;
    uint8_t mpr = 0;

    memset(ctx, 0, sizeof(*ctx));
    ctx->fd = -1;

    rc = vmostConnect(most_on_msg, ctx, 0);
    if (rc != 0) {
        printf("MOST_OPEN_FAIL vmostConnect=%d (%s)\n", rc, vmostErrToString(rc));
        return 0;
    }
    ctx->connected = 1;
    if (vmostFileDescriptorGet(&ctx->fd) != 0 || ctx->fd < 0) {
        printf("MOST_OPEN_FAIL vmostFileDescriptorGet\n");
        vmostDisconnect();
        ctx->connected = 0;
        return 0;
    }
    vmostOwnAddrGet(&own);
    vmostMPRGet(&mpr);
    rc = vmostFblockShadowRegister((uint8_t)OBD_MOST_FBLOCK, (uint8_t)OBD_MOST_INST);
    if (rc != 0) {
        printf("MOST_OPEN_FAIL shadowRegister(06.F0)=%d (%s)\n", rc, vmostErrToString(rc));
        vmostDisconnect();
        ctx->connected = 0;
        return 0;
    }
    ctx->shadow_ok = 1;
    printf("MOST_OPEN_OK own=0x%04X mpr=%u shadow=0x06/0xF0 fd=%d\n", own, mpr, ctx->fd);
    return 1;
}

static void most_close(MostTunnelCtx *ctx) {
    if (!ctx) {
        return;
    }
    if (ctx->shadow_ok) {
        vmostFblockShadowDeregister((uint8_t)OBD_MOST_FBLOCK, (uint8_t)OBD_MOST_INST);
        ctx->shadow_ok = 0;
    }
    if (ctx->connected) {
        vmostDisconnect();
        ctx->connected = 0;
    }
    ctx->fd = -1;
}

static int most_exchange(MostTunnelCtx *ctx, uint8_t ecu,
                         const uint8_t *req, size_t req_len,
                         uint8_t *reply, size_t reply_cap,
                         unsigned timeout_ms,
                         uint8_t *nrc_out,
                         unsigned *pending_out,
                         unsigned *busy_out) {
    uint8_t frame[64];
    size_t flen;
    VMost_Msg_t msg;
    uint64_t end;
    uint64_t resend_at = 0;

    if (nrc_out) *nrc_out = 0;
    if (pending_out) *pending_out = 0;
    if (busy_out) *busy_out = 0;
    if (!ctx || !ctx->shadow_ok || !obd_is_readonly_req(req, req_len)) {
        return OBD_ERR_LINK;
    }
    flen = obd_most_frame(ecu, req, req_len, frame, sizeof(frame));
    if (flen == 0) {
        return OBD_ERR_LINK;
    }

    ctx->want = req;
    ctx->want_len = req_len;
    ctx->got_len = 0;
    ctx->got_nrc = 0;
    ctx->pending_count = 0;
    ctx->busy_count = 0;
    ctx->last_unmatched_len = 0;

    memset(&msg, 0, sizeof(msg));
    msg.dev_addr = 0xFFFFu;
    msg.fblock_id = (uint8_t)OBD_MOST_FBLOCK;
    msg.inst_id = (uint8_t)OBD_MOST_INST;
    msg.func_id = (uint16_t)OBD_MOST_FKT;
    msg.op_type = OBD_MOST_OP_START;
    msg.data_len = (uint16_t)flen;
    msg.data = frame;
    msg.reserved_14 = 0;

    end = obd_mono_ms() + (timeout_ms ? timeout_ms : 2000u);
    if (vmostMostMsgSend(&msg) != 0) {
        ctx->want = NULL;
        return OBD_ERR_LINK;
    }

    while ((ctx->got_len == 0 || ctx->got_len == OBD_ERR_BUSY) && g_running) {
        uint64_t now = obd_mono_ms();
        uint64_t until;
        struct pollfd pfd;
        if (now >= end) {
            break;
        }
        if (ctx->got_len == OBD_ERR_BUSY && resend_at == 0) {
            ctx->busy_count++;
            resend_at = now + 60u;
        }
        if (resend_at != 0 && now >= resend_at) {
            resend_at = 0;
            ctx->got_len = 0;
            if (vmostMostMsgSend(&msg) != 0) {
                ctx->want = NULL;
                return OBD_ERR_LINK;
            }
            continue;
        }
        until = (resend_at != 0 && resend_at < end) ? resend_at : end;
        pfd.fd = ctx->fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        if (poll(&pfd, 1, (int)(until - now)) > 0) {
            vmostProcessMessages();
        }
    }

    ctx->want = NULL;
    if (pending_out) *pending_out = ctx->pending_count;
    if (busy_out) *busy_out = ctx->busy_count;

    if (ctx->got_len == OBD_ERR_NRC) {
        if (nrc_out) *nrc_out = ctx->got_nrc;
        return OBD_ERR_NRC;
    }
    if (ctx->got_len <= 0) {
        return OBD_ERR_TIMEOUT;
    }
    if ((size_t)ctx->got_len > reply_cap) {
        return OBD_ERR_LINK;
    }
    memcpy(reply, ctx->got, (size_t)ctx->got_len);
    return ctx->got_len;
}

/* ---------- Generic Channel Abstraction ---------- */
typedef struct {
    const char *name;
    int is_most;
    int hsfz_fd;
    MostTunnelCtx *most;
    unsigned spacing_ms;
    unsigned timeout_ms;
    /* Summary counters */
    unsigned ok_ecus;
    unsigned total_dtcs;
    unsigned obd_pids_ok;
    unsigned dme_dids_ok;
    unsigned egs_dids_ok;
    uint64_t lat_sum_ms;
    unsigned lat_samples;
    char ecu_summary[128];
} Channel;

static int ch_exchange_tmo(Channel *ch, uint8_t ecu,
                           const uint8_t *req, size_t req_len,
                           uint8_t *reply, size_t reply_cap,
                           unsigned timeout_override_ms,
                           uint8_t *nrc_out, unsigned *pend_out, unsigned *busy_out,
                           unsigned *ms_out) {
    uint64_t t0 = obd_mono_ms();
    unsigned tmo = timeout_override_ms ? timeout_override_ms : ch->timeout_ms;
    int r;
    if (busy_out) *busy_out = 0;
    if (ch->is_most) {
        r = most_exchange(ch->most, ecu, req, req_len, reply, reply_cap,
                          tmo, nrc_out, pend_out, busy_out);
    } else {
        r = obd_hsfz_exchange(ch->hsfz_fd, ecu, req, req_len, reply, reply_cap,
                              tmo, nrc_out, pend_out, &g_running);
    }
    {
        uint64_t dt = obd_mono_ms() - t0;
        if (ms_out) *ms_out = (unsigned)dt;
        if (r > 0) {
            ch->lat_sum_ms += dt;
            ch->lat_samples++;
        }
    }
    if (ch->spacing_ms) {
        sleep_ms(ch->spacing_ms);
    }
    return r;
}

static int ch_exchange(Channel *ch, uint8_t ecu,
                       const uint8_t *req, size_t req_len,
                       uint8_t *reply, size_t reply_cap,
                       uint8_t *nrc_out, unsigned *pend_out, unsigned *busy_out,
                       unsigned *ms_out) {
    return ch_exchange_tmo(ch, ecu, req, req_len, reply, reply_cap, 0u,
                           nrc_out, pend_out, busy_out, ms_out);
}

static void append_str(char *dst, size_t cap, const char *src) {
    size_t used = strlen(dst);
    if (used + 1u >= cap) return;
    snprintf(dst + used, cap - used, "%s", src);
}

/* ---------- Read-Only ECU & B48 Signal Suite ---------- */
static void run_suite(Channel *ch) {
    static const struct { uint8_t addr; const char *name; } ecus[] = {
        {0x12u, "DME"},
        {0x18u, "EGS"},
        {0x29u, "DSC"},
        {0x40u, "BDC"},
        {0x60u, "KOMBI"},
        {0x63u, "HU"},
    };
    static const uint8_t obd_pids[] = {
        0x04u, 0x05u, 0x06u, 0x07u, 0x0Bu, 0x0Cu, 0x0Du, 0x0Eu, 0x0Fu,
        0x10u, 0x11u, 0x23u, 0x33u, 0x3Cu, 0x42u, 0x44u, 0x46u, 0x5Cu, 0x5Eu
    };
    static const struct { uint16_t did; const char *label; } dme_dids[] = {
        {0x4201u, "AmbientPress"},
        {0x4205u, "BoostAbs"},
        {0x4203u, "BoostCand4203"},
        {0x4204u, "BoostCand4204"},
        {0x4206u, "BoostCand4206"},
        {0x5889u, "LambdaAFR"},
        {0x4A49u, "IgnTiming"},
        {0x580Fu, "IntakeAirTemp"},
        {0x56D7u, "RailPress"},
        {0x586Fu, "OilPress"},
        {0x4300u, "CoolantTemp"},
        {0x5776u, "FuelQualityRON"},
        {0x580Bu, "DmeCand580B"},
        {0x5810u, "DmeCand5810"},
        {0x5814u, "DmeCand5814"},
        {0x5818u, "DmeCand5818"},
        {0xF187u, "DmePartNoF187"},
        {0xF18Au, "DmeSupplF18A"},
    };
    static const struct { uint16_t did; const char *label; } egs_dids[] = {
        {0xF187u, "EgsPartNoF187"},
        {0xF18Au, "EgsSupplF18A"},
        {0xF150u, "EgsHwIdF150"},
        {0xDA2Eu, "GearSelectorDA2E"},
        {0xDA12u, "TransTempDA12"},
        {0xDA14u, "EgsCandDA14"},
        {0xDA15u, "EgsCandDA15"},
        {0xDA16u, "EgsCandDA16"},
        {0xDA17u, "EgsCandDA17"},
        {0xDA18u, "EgsCandDA18"},
        {0xDA19u, "EgsCandDA19"},
        {0xDA1Au, "EgsCandDA1A"},
        {0xDA1Bu, "EgsCandDA1B"},
        {0xDA1Cu, "EgsCandDA1C"},
        {0xDA1Du, "EgsCandDA1D"},
        {0xDA1Eu, "EgsCandDA1E"},
        {0xDA1Fu, "EgsCandDA1F"},
        {0x4000u, "EgsCand4000"},
        {0x4001u, "EgsCand4001"},
        {0x4002u, "EgsCand4002"},
        {0x4003u, "EgsCand4003"},
        {0x4004u, "EgsCand4004"},
        {0x4005u, "EgsCand4005"},
        {0x4006u, "EgsCand4006"},
        {0x4007u, "EgsCand4007"},
        {0x4008u, "EgsCand4008"},
        {0x4009u, "EgsCand4009"},
        {0x400Au, "EgsCand400A"},
        {0x400Bu, "EgsCand400B"},
        {0x400Cu, "EgsCand400C"},
        {0x400Du, "EgsCand400D"},
        {0x400Eu, "EgsCand400E"},
        {0x400Fu, "EgsCand400F"},
        {0x4010u, "EgsCand4010"},
        {0x4011u, "EgsCand4011"},
        {0x4012u, "EgsCand4012"},
        {0x4013u, "EgsCand4013"},
        {0x4014u, "EgsCand4014"},
        {0x4015u, "EgsCand4015"},
        {0x4016u, "EgsCand4016"},
        {0x4017u, "EgsCand4017"},
        {0x4018u, "EgsCand4018"},
        {0x4019u, "EgsCand4019"},
        {0x401Au, "EgsCand401A"},
        {0x401Bu, "EgsCand401B"},
        {0x401Cu, "EgsCand401C"},
        {0x401Du, "EgsCand401D"},
        {0x401Eu, "EgsCand401E"},
        {0x401Fu, "EgsCand401F"},
        {0x4020u, "EgsCand4020"},
        {0xD100u, "EgsCandD100"},
        {0xD101u, "EgsCandD101"},
        {0xD102u, "EgsCandD102"},
        {0x5900u, "EgsCand5900"},
        {0x5901u, "EgsCand5901"},
        {0x5902u, "EgsCand5902"},
    };

    uint8_t reply[4096];
    char hexbuf[256];
    char desc[128];
    size_t i;
    int has_amb = 0, has_boost_abs = 0;
    double amb_kpa = 0.0, boost_abs_kpa = 0.0;
    int dme_reachable = 0;
    int egs_reachable = 0;

    printf("\n--- [%s] 1. Multi-ECU Reachability & DTC Scan (0x19 0x02 0xAF) ---\n", ch->name);
    for (i = 0; i < sizeof(ecus) / sizeof(ecus[0]) && g_running; ++i) {
        uint8_t req_sess[3] = {0x22u, 0xF1u, 0x86u};
        uint8_t req_dtc[3]  = {0x19u, 0x02u, 0xAFu};
        uint8_t nrc = 0;
        unsigned pend = 0, busy = 0, ms = 0;
        int r_sess, r_dtc;
        int ecu_alive = 0;

        r_sess = ch_exchange(ch, ecus[i].addr, req_sess, sizeof(req_sess),
                             reply, sizeof(reply), &nrc, &pend, &busy, &ms);
        if (r_sess > 0) {
            ecu_alive = 1;
            obd_format_hex(reply, (size_t)r_sess, hexbuf, sizeof(hexbuf));
            printf("ECU 0x%02X (%-5s) 22F186 OK   %3ums pend=%u busy=%u raw=[%s]\n",
                   ecus[i].addr, ecus[i].name, ms, pend, busy, hexbuf);
        } else if (r_sess == OBD_ERR_NRC) {
            ecu_alive = 1;
            printf("ECU 0x%02X (%-5s) 22F186 NRC=0x%02X %3ums pend=%u busy=%u\n",
                   ecus[i].addr, ecus[i].name, nrc, ms, pend, busy);
        } else {
            printf("ECU 0x%02X (%-5s) 22F186 ERR=%d %3ums\n",
                   ecus[i].addr, ecus[i].name, r_sess, ms);
        }

        r_dtc = ch_exchange_tmo(ch, ecus[i].addr, req_dtc, sizeof(req_dtc),
                                reply, sizeof(reply), 5000u, &nrc, &pend, &busy, &ms);
        if (r_dtc > 0) {
            ObdDtcEntry dtcs[64];
            uint8_t avail = 0;
            size_t total = 0;
            int n_stored;
            ecu_alive = 1;
            n_stored = obd_parse_dtc_list(reply, (size_t)r_dtc, &avail, &total, dtcs, 64);
            printf("ECU 0x%02X (%-5s) 1902AF OK   %3ums pend=%u busy=%u bytes=%d availMask=0x%02X dtcCount=%zu\n",
                   ecus[i].addr, ecus[i].name, ms, pend, busy, r_dtc, avail, total);
            if (n_stored > 0) {
                int j;
                ch->total_dtcs += (unsigned)total;
                for (j = 0; j < n_stored; ++j) {
                    uint8_t st = dtcs[j].status;
                    printf("    DTC %06X  status=0x%02X [%s%s%s%s]\n",
                           dtcs[j].code, st,
                           (st & 0x01u) ? "ACTIVE " : "",
                           (st & 0x04u) ? "PENDING " : "",
                           (st & 0x08u) ? "CONFIRMED " : "",
                           (st & 0x80u) ? "MIL" : "");
                }
            }
        } else if (r_dtc == OBD_ERR_NRC) {
            ecu_alive = 1;
            printf("ECU 0x%02X (%-5s) 1902AF NRC=0x%02X %3ums pend=%u busy=%u\n",
                   ecus[i].addr, ecus[i].name, nrc, ms, pend, busy);
        } else {
            printf("ECU 0x%02X (%-5s) 1902AF ERR=%d %3ums pend=%u busy=%u",
                   ecus[i].addr, ecus[i].name, r_dtc, ms, pend, busy);
            if (ch->is_most && ch->most && ch->most->last_unmatched_len > 0) {
                obd_format_hex(ch->most->last_unmatched, ch->most->last_unmatched_len, hexbuf, sizeof(hexbuf));
                printf(" last_rx=[%s]", hexbuf);
            }
            printf("\n");
            /* Read-only fallback check: 19 01 AF (count only) */
            if (g_running) {
                uint8_t req_cnt[3] = {0x19u, 0x01u, 0xAFu};
                int r_cnt = ch_exchange_tmo(ch, ecus[i].addr, req_cnt, sizeof(req_cnt),
                                            reply, sizeof(reply), 3000u, &nrc, &pend, &busy, &ms);
                if (r_cnt > 0) {
                    obd_format_hex(reply, (size_t)r_cnt, hexbuf, sizeof(hexbuf));
                    printf("ECU 0x%02X (%-5s) 1901AF OK   %3ums pend=%u busy=%u raw=[%s]\n",
                           ecus[i].addr, ecus[i].name, ms, pend, busy, hexbuf);
                } else if (r_cnt == OBD_ERR_NRC) {
                    printf("ECU 0x%02X (%-5s) 1901AF NRC=0x%02X %3ums\n",
                           ecus[i].addr, ecus[i].name, nrc, ms);
                } else {
                    printf("ECU 0x%02X (%-5s) 1901AF ERR=%d %3ums\n",
                           ecus[i].addr, ecus[i].name, r_cnt, ms);
                }
            }
        }

        if (ecu_alive) {
            char tag[16];
            ch->ok_ecus++;
            snprintf(tag, sizeof(tag), "%s%s", ch->ecu_summary[0] ? "," : "", ecus[i].name);
            append_str(ch->ecu_summary, sizeof(ch->ecu_summary), tag);
            if (ecus[i].addr == 0x12u) dme_reachable = 1;
            if (ecus[i].addr == 0x18u) egs_reachable = 1;
        }
    }

    if (dme_reachable && g_running) {
        static const uint8_t bmap_pids[] = {0x00u, 0x20u, 0x40u, 0x60u, 0x80u, 0xA0u};
        uint8_t supported[256];
        memset(supported, 0, sizeof(supported));

        printf("\n--- [%s] 2. DME (0x12) OBD-II Mode 01 Supported Bitmaps ---\n", ch->name);
        for (i = 0; i < sizeof(bmap_pids) && g_running; ++i) {
            uint8_t req[2] = {0x01u, bmap_pids[i]};
            uint8_t nrc = 0;
            unsigned pend = 0, busy = 0, ms = 0;
            int r = ch_exchange(ch, 0x12u, req, sizeof(req), reply, sizeof(reply), &nrc, &pend, &busy, &ms);
            if (r >= 6 && reply[0] == 0x41u && reply[1] == bmap_pids[i]) {
                uint32_t mask = ((uint32_t)reply[2] << 24) | ((uint32_t)reply[3] << 16) |
                                ((uint32_t)reply[4] << 8) | (uint32_t)reply[5];
                unsigned bit;
                printf("OBD 01 %02X OK %3ums bitmap=%08X\n", bmap_pids[i], ms, mask);
                for (bit = 0; bit < 32u; ++bit) {
                    if (mask & (1u << (31u - bit))) {
                        unsigned pid = bmap_pids[i] + bit + 1u;
                        if (pid < 256u) supported[pid] = 1;
                    }
                }
                if ((mask & 1u) == 0u) {
                    break; /* bit 0 = next range supported */
                }
            } else {
                printf("OBD 01 %02X r=%d nrc=0x%02X %3ums\n", bmap_pids[i], r, nrc, ms);
                break;
            }
        }

        printf("\n--- [%s] 3. DME (0x12) OBD-II Mode 01 Live Sample ---\n", ch->name);
        for (i = 0; i < sizeof(obd_pids) && g_running; ++i) {
            uint8_t pid = obd_pids[i];
            uint8_t req[2] = {0x01u, pid};
            uint8_t nrc = 0;
            unsigned pend = 0, busy = 0, ms = 0;
            int r;
            if (!supported[pid] && pid != 0x05u && pid != 0x0Cu && pid != 0x0Fu && pid != 0x42u) {
                continue;
            }
            r = ch_exchange(ch, 0x12u, req, sizeof(req), reply, sizeof(reply), &nrc, &pend, &busy, &ms);
            if (r > 2) {
                double val = 0.0;
                ch->obd_pids_ok++;
                obd_format_hex(reply + 2, (size_t)(r - 2), hexbuf, sizeof(hexbuf));
                if (obd_decode_obd_pid(pid, reply + 2, (size_t)(r - 2), &val, desc, sizeof(desc))) {
                    printf("OBD 01 %02X OK %3ums raw=[%-11s] => %s\n", pid, ms, hexbuf, desc);
                } else {
                    printf("OBD 01 %02X OK %3ums raw=[%s]\n", pid, ms, hexbuf);
                }
            } else {
                printf("OBD 01 %02X r=%d nrc=0x%02X %3ums\n", pid, r, nrc, ms);
            }
        }

        printf("\n--- [%s] 4. DME (0x12) BMW UDS 0x22 Candidate DIDs (B48) ---\n", ch->name);
        for (i = 0; i < sizeof(dme_dids) / sizeof(dme_dids[0]) && g_running; ++i) {
            uint16_t did = dme_dids[i].did;
            uint8_t req[3] = {0x22u, (uint8_t)(did >> 8), (uint8_t)(did & 0xFFu)};
            uint8_t nrc = 0;
            unsigned pend = 0, busy = 0, ms = 0;
            int r = ch_exchange(ch, 0x12u, req, sizeof(req), reply, sizeof(reply), &nrc, &pend, &busy, &ms);
            if (r > 3) {
                double val = 0.0;
                ch->dme_dids_ok++;
                obd_format_hex(reply + 3, (size_t)(r - 3), hexbuf, sizeof(hexbuf));
                if (obd_decode_bmw_did(0x12u, did, reply + 3, (size_t)(r - 3), &val, desc, sizeof(desc))) {
                    printf("DME 22 %04X (%-14s) OK %3ums len=%d raw=[%-11s] => %s\n",
                           did, dme_dids[i].label, ms, r - 3, hexbuf, desc);
                    if (did == 0x4201u) { has_amb = 1; amb_kpa = val; }
                    if (did == 0x4205u) { has_boost_abs = 1; boost_abs_kpa = val; }
                } else {
                    printf("DME 22 %04X (%-14s) OK %3ums len=%d raw=[%s]\n",
                           did, dme_dids[i].label, ms, r - 3, hexbuf);
                }
            } else if (r == OBD_ERR_NRC) {
                printf("DME 22 %04X (%-14s) NRC=0x%02X %3ums\n", did, dme_dids[i].label, nrc, ms);
            } else {
                printf("DME 22 %04X (%-14s) ERR=%d %3ums\n", did, dme_dids[i].label, r, ms);
            }
        }
        if (has_amb && has_boost_abs) {
            double rel_kpa = boost_abs_kpa - amb_kpa;
            printf("DME COMPUTED_BOOST: abs=%.2f kPa - amb=%.2f kPa = %.2f kPa (%.3f bar / %.2f psi)\n",
                   boost_abs_kpa, amb_kpa, rel_kpa, rel_kpa / 100.0, rel_kpa * 0.1450377);
        }
    }

    if (egs_reachable && g_running) {
        printf("\n--- [%s] 5. EGS (0x18) BMW UDS 0x22 Candidate DIDs ---\n", ch->name);
        for (i = 0; i < sizeof(egs_dids) / sizeof(egs_dids[0]) && g_running; ++i) {
            uint16_t did = egs_dids[i].did;
            uint8_t req[3] = {0x22u, (uint8_t)(did >> 8), (uint8_t)(did & 0xFFu)};
            uint8_t nrc = 0;
            unsigned pend = 0, busy = 0, ms = 0;
            int r = ch_exchange(ch, 0x18u, req, sizeof(req), reply, sizeof(reply), &nrc, &pend, &busy, &ms);
            if (r > 3) {
                double val = 0.0;
                ch->egs_dids_ok++;
                obd_format_hex(reply + 3, (size_t)(r - 3), hexbuf, sizeof(hexbuf));
                if (obd_decode_bmw_did(0x18u, did, reply + 3, (size_t)(r - 3), &val, desc, sizeof(desc))) {
                    printf("EGS 22 %04X (%-16s) OK %3ums len=%d raw=[%-11s] => %s\n",
                           did, egs_dids[i].label, ms, r - 3, hexbuf, desc);
                } else {
                    printf("EGS 22 %04X (%-16s) OK %3ums len=%d raw=[%s]\n",
                           did, egs_dids[i].label, ms, r - 3, hexbuf);
                }
            } else if (r == OBD_ERR_NRC) {
                printf("EGS 22 %04X (%-16s) NRC=0x%02X %3ums\n", did, egs_dids[i].label, nrc, ms);
            } else {
                printf("EGS 22 %04X (%-16s) ERR=%d %3ums\n", did, egs_dids[i].label, r, ms);
            }
        }
    }
}

int main(int argc, char **argv) {
    const char *mode = "online";
    const char *explicit_gw = NULL;
    int skip_hsfz = 0;
    int skip_most = 0;
    int i;

    Channel hsfz_ch;
    Channel most_ch;
    int hsfz_ok = 0;
    int most_ok = 0;
    char gw_ip[16] = "";
    char hsfz_reason[96] = "not_run";
    char most_reason[96] = "not_run";

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    setvbuf(stdout, NULL, _IOLBF, 0);

    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            mode = argv[++i];
        } else if (strcmp(argv[i], "--gateway") == 0 && i + 1 < argc) {
            explicit_gw = argv[++i];
        } else if (strcmp(argv[i], "--skip-hsfz") == 0) {
            skip_hsfz = 1;
        } else if (strcmp(argv[i], "--skip-most") == 0) {
            skip_most = 1;
        }
    }

    memset(&hsfz_ch, 0, sizeof(hsfz_ch));
    memset(&most_ch, 0, sizeof(most_ch));
    hsfz_ch.name = "HSFZ";
    hsfz_ch.is_most = 0;
    hsfz_ch.hsfz_fd = -1;
    hsfz_ch.spacing_ms = 25u;
    hsfz_ch.timeout_ms = 1500u;

    most_ch.name = "MOST";
    most_ch.is_most = 1;
    most_ch.hsfz_fd = -1;
    most_ch.spacing_ms = 50u;
    most_ch.timeout_ms = 2200u;

    printf("================ OBD_PROBE_START mode=%s ================\n", mode);

    /* ---------- Channel A: HSFZ ---------- */
    if (!skip_hsfz && g_running) {
        ObdGatewayHit hits[8];
        int disc_err = 0;
        int n_hits;
        printf("\n=== CHANNEL A: HSFZ (vbr0 UDP 6811 / TCP 6801) ===\n");
        n_hits = obd_hsfz_discover("169.254.255.255", OBD_HSFZ_UDP_PORT, 1200u, hits, 8, &disc_err);
        if (n_hits < 0) {
            printf("HSFZ_DISCOVER_ERR errno=%d (%s)\n", disc_err, strerror(disc_err));
            snprintf(hsfz_reason, sizeof(hsfz_reason), "discover_errno_%d", disc_err);
        } else if (n_hits == 0) {
            printf("HSFZ_DISCOVER_NONE (0 replies on 169.254.255.255:6811)\n");
            snprintf(hsfz_reason, sizeof(hsfz_reason), "no_gateway_reply");
        } else {
            int j;
            printf("HSFZ_DISCOVER_OK count=%d\n", n_hits);
            for (j = 0; j < n_hits; ++j) {
                printf("  HIT[%d] ip=%s diag_adr=%s info=\"%s\"\n",
                       j, hits[j].ip, hits[j].diag_adr[0] ? hits[j].diag_adr : "?", hits[j].info);
                if (!gw_ip[0] && strcmp(hits[j].diag_adr, "10") == 0) {
                    strncpy(gw_ip, hits[j].ip, sizeof(gw_ip) - 1);
                }
            }
            if (!gw_ip[0]) {
                strncpy(gw_ip, hits[0].ip, sizeof(gw_ip) - 1);
            }
        }

        if (!gw_ip[0] && explicit_gw && explicit_gw[0]) {
            strncpy(gw_ip, explicit_gw, sizeof(gw_ip) - 1);
            printf("HSFZ_USING_EXPLICIT_GW ip=%s\n", gw_ip);
        }

        if (gw_ip[0]) {
            int conn_err = 0;
            int fd = obd_hsfz_connect(gw_ip, OBD_HSFZ_TCP_PORT, 1500u, &g_running, &conn_err);
            if (fd < 0) {
                printf("HSFZ_CONNECT_FAIL ip=%s:6801 errno=%d (%s)\n", gw_ip, conn_err, strerror(conn_err));
                snprintf(hsfz_reason, sizeof(hsfz_reason), "connect_%s_errno_%d", gw_ip, conn_err);
            } else {
                printf("HSFZ_CONNECT_OK ip=%s:6801\n", gw_ip);
                hsfz_ch.hsfz_fd = fd;
                hsfz_ok = 1;
                snprintf(hsfz_reason, sizeof(hsfz_reason), "ok(%s)", gw_ip);
                run_suite(&hsfz_ch);
                close(fd);
                hsfz_ch.hsfz_fd = -1;
            }
        }
    }

    /* ---------- Channel B: MOST Diagnosis Tunnel ---------- */
    if (!skip_most && g_running) {
        MostTunnelCtx mctx;
        printf("\n=== CHANNEL B: MOST DIAG TUNNEL (FBlock 0x06 / Inst 0xF0 / Routine 0x0F0B) ===\n");
        if (most_open(&mctx)) {
            most_ch.most = &mctx;
            most_ok = 1;
            snprintf(most_reason, sizeof(most_reason), "ok(0x06/0xF0)");
            run_suite(&most_ch);
            most_close(&mctx);
            most_ch.most = NULL;
        } else {
            snprintf(most_reason, sizeof(most_reason), "most_open_failed");
        }
    }

    printf("\n=== SUMMARY_BEGIN ===\n");
    printf("MODE=%s\n", mode);
    printf("HSFZ_LINK=%s ecus=%u(%s) dtcs=%u obd_ok=%u dme_did_ok=%u egs_did_ok=%u avg_ms=%u\n",
           hsfz_reason,
           hsfz_ch.ok_ecus, hsfz_ch.ecu_summary[0] ? hsfz_ch.ecu_summary : "none",
           hsfz_ch.total_dtcs, hsfz_ch.obd_pids_ok, hsfz_ch.dme_dids_ok, hsfz_ch.egs_dids_ok,
           hsfz_ch.lat_samples ? (unsigned)(hsfz_ch.lat_sum_ms / hsfz_ch.lat_samples) : 0u);
    printf("MOST_LINK=%s ecus=%u(%s) dtcs=%u obd_ok=%u dme_did_ok=%u egs_did_ok=%u avg_ms=%u\n",
           most_reason,
           most_ch.ok_ecus, most_ch.ecu_summary[0] ? most_ch.ecu_summary : "none",
           most_ch.total_dtcs, most_ch.obd_pids_ok, most_ch.dme_dids_ok, most_ch.egs_dids_ok,
           most_ch.lat_samples ? (unsigned)(most_ch.lat_sum_ms / most_ch.lat_samples) : 0u);
    printf("=== SUMMARY_END ===\n");
    printf("================ OBD_PROBE_DONE hsfz=%d most=%d ================\n", hsfz_ok, most_ok);
    return (hsfz_ok || most_ok) ? 0 : 0;
}
