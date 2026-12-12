#define _POSIX_C_SOURCE 200809L
#include "obd_proto.h"

#include <arpa/inet.h>
#include <assert.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void test_readonly_allowlist(void) {
    const uint8_t ok_obd[2]   = {0x01, 0x0C};
    const uint8_t ok_did[3]   = {0x22, 0x42, 0x05};
    const uint8_t ok_dtc1[3]  = {0x19, 0x01, 0xAF};
    const uint8_t ok_dtc2[3]  = {0x19, 0x02, 0xAF};
    const uint8_t bad_clr[4]  = {0x14, 0xFF, 0xFF, 0xFF};
    const uint8_t bad_sess[2] = {0x10, 0x03};
    const uint8_t bad_wr[4]   = {0x2E, 0x42, 0x05, 0x00};
    const uint8_t bad_rc[4]   = {0x31, 0x01, 0x0F, 0x0B};
    const uint8_t bad_dtc3[3] = {0x19, 0x04, 0xAF};

    assert(obd_is_readonly_req(ok_obd, sizeof(ok_obd)) == 1);
    assert(obd_is_readonly_req(ok_did, sizeof(ok_did)) == 1);
    assert(obd_is_readonly_req(ok_dtc1, sizeof(ok_dtc1)) == 1);
    assert(obd_is_readonly_req(ok_dtc2, sizeof(ok_dtc2)) == 1);
    assert(obd_is_readonly_req(bad_clr, sizeof(bad_clr)) == 0);
    assert(obd_is_readonly_req(bad_sess, sizeof(bad_sess)) == 0);
    assert(obd_is_readonly_req(bad_wr, sizeof(bad_wr)) == 0);
    assert(obd_is_readonly_req(bad_rc, sizeof(bad_rc)) == 0);
    assert(obd_is_readonly_req(bad_dtc3, sizeof(bad_dtc3)) == 0);
    assert(obd_is_readonly_req(ok_did, 2) == 0);
    assert(obd_is_readonly_req(NULL, 3) == 0);
}

static void test_most_frame_and_parse(void) {
    const uint8_t req[3] = {0x22, 0x42, 0x05};
    const uint8_t bad[4] = {0x14, 0xFF, 0xFF, 0xFF};
    uint8_t out[64];
    size_t n = obd_most_frame(0x12, req, sizeof(req), out, sizeof(out));
    assert(n == 12);
    assert(out[0] == 0x63 && out[1] == 0xF0);
    assert(out[2] == 0x31 && out[3] == 0x01 && out[4] == 0x0F && out[5] == 0x0B);
    assert(out[6] == 0x12 && out[7] == 0x00 && out[8] == 0x03);
    assert(out[9] == 0x22 && out[10] == 0x42 && out[11] == 0x05);

    /* Write request must be refused by obd_most_frame */
    assert(obd_most_frame(0x12, bad, sizeof(bad), out, sizeof(out)) == 0);

    /* Positive tunnel response */
    {
        const uint8_t rsp[] = {0xF0, 0x63, 0x71, 0x01, 0x0F, 0x0B, 0x12, 0x00, 0x05, 0x62, 0x42, 0x05, 0x32, 0x80};
        const uint8_t *inner = NULL;
        size_t ilen = 0;
        uint8_t nrc = 0;
        assert(obd_most_parse(rsp, sizeof(rsp), &inner, &ilen, &nrc) == 1);
        assert(ilen == 5 && inner[0] == 0x62 && inner[3] == 0x32 && inner[4] == 0x80);
    }

    /* Tunnel routine busy NRC 0x21 */
    {
        const uint8_t rsp[] = {0xF0, 0x63, 0x7F, 0x31, 0x21};
        const uint8_t *inner = NULL;
        size_t ilen = 0;
        uint8_t nrc = 0;
        assert(obd_most_parse(rsp, sizeof(rsp), &inner, &ilen, &nrc) == OBD_ERR_NRC);
        assert(nrc == 0x21);
    }
}

static void test_decoders(void) {
    double v = 0.0;
    char desc[128];

    /* Boost abs 4205: 0x3280 = 12928 -> 101.0 kPa */
    {
        const uint8_t p[2] = {0x32, 0x80};
        assert(obd_decode_bmw_did(0x12, 0x4205, p, 2, &v, desc, sizeof(desc)) == 1);
        assert(fabs(v - 101.0) < 0.01);
    }
    /* Ambient 4201: 0x6400 = 25600 -> 100.0 kPa */
    {
        const uint8_t p[2] = {0x64, 0x00};
        assert(obd_decode_bmw_did(0x12, 0x4201, p, 2, &v, desc, sizeof(desc)) == 1);
        assert(fabs(v - 100.0) < 0.01);
    }
    /* Fuel quality 5776: 0x00 -> 98.0 RON */
    {
        const uint8_t p[1] = {0x00};
        assert(obd_decode_bmw_did(0x12, 0x5776, p, 1, &v, desc, sizeof(desc)) == 1);
        assert(fabs(v - 98.0) < 0.01);
    }
    /* EGS trans temp DA12: 0x0088 = 136 -> 88.0 C */
    {
        const uint8_t p[2] = {0x00, 0x88};
        assert(obd_decode_bmw_did(0x18, 0xDA12, p, 2, &v, desc, sizeof(desc)) == 1);
        assert(fabs(v - 88.0) < 0.01);
    }
    /* OBD RPM 0C: 0x0C80 = 3200 -> 800 rpm */
    {
        const uint8_t p[2] = {0x0C, 0x80};
        assert(obd_decode_obd_pid(0x0C, p, 2, &v, desc, sizeof(desc)) == 1);
        assert(fabs(v - 800.0) < 0.01);
    }
    /* DTC parser */
    {
        const uint8_t r[] = {0x59, 0x02, 0xFF, 0x10, 0x20, 0x01, 0x09, 0x1F, 0x05, 0x12, 0x04};
        ObdDtcEntry out[4];
        uint8_t avail = 0;
        size_t total = 0;
        int n = obd_parse_dtc_list(r, sizeof(r), &avail, &total, out, 4);
        assert(n == 2 && total == 2 && avail == 0xFF);
        assert(out[0].code == 0x102001 && out[0].status == 0x09);
        assert(out[1].code == 0x1F0512 && out[1].status == 0x04);
    }
}

typedef struct {
    int listen_fd;
    uint16_t port;
} MockGw;

static void send_hsfz(int fd, uint16_t type, const uint8_t *body, size_t len) {
    uint8_t hdr[6];
    hdr[0] = (uint8_t)(len >> 24);
    hdr[1] = (uint8_t)(len >> 16);
    hdr[2] = (uint8_t)(len >> 8);
    hdr[3] = (uint8_t)(len & 0xFF);
    hdr[4] = (uint8_t)(type >> 8);
    hdr[5] = (uint8_t)(type & 0xFF);
    assert(send(fd, hdr, 6, 0) == 6);
    if (len > 0) {
        assert(send(fd, body, len, 0) == (ssize_t)len);
    }
}

static void *mock_gw_thread(void *arg) {
    MockGw *gw = (MockGw *)arg;
    int cfd = accept(gw->listen_fd, NULL, NULL);
    uint8_t buf[64];
    ssize_t n;
    assert(cfd >= 0);

    /* Request 1: 22 42 05 -> send ACK, ALIVE_REQ (expect ALIVE_RSP), NRC 78 Pending, then Positive reply */
    n = recv(cfd, buf, 11, MSG_WAITALL);
    assert(n == 11 && buf[7] == 0x12 && buf[8] == 0x22 && buf[9] == 0x42 && buf[10] == 0x05);
    {
        const uint8_t ack[2] = {0xF4, 0x12};
        const uint8_t pend[5] = {0x12, 0xF4, 0x7F, 0x22, 0x78};
        const uint8_t pos[7]  = {0x12, 0xF4, 0x62, 0x42, 0x05, 0x32, 0x80};
        uint8_t alive_rsp[8];
        send_hsfz(cfd, OBD_HSFZ_TYPE_ACK, ack, sizeof(ack));
        send_hsfz(cfd, OBD_HSFZ_TYPE_ALIVE_REQ, NULL, 0);
        assert(recv(cfd, alive_rsp, 8, MSG_WAITALL) == 8);
        assert(alive_rsp[5] == OBD_HSFZ_TYPE_ALIVE_RSP && alive_rsp[7] == 0xF4);
        send_hsfz(cfd, OBD_HSFZ_TYPE_DATA, pend, sizeof(pend));
        send_hsfz(cfd, OBD_HSFZ_TYPE_DATA, pos, sizeof(pos));
    }

    /* Request 2: 22 99 99 -> NRC 0x31 */
    n = recv(cfd, buf, 11, MSG_WAITALL);
    assert(n == 11 && buf[9] == 0x99 && buf[10] == 0x99);
    {
        const uint8_t neg[5] = {0x12, 0xF4, 0x7F, 0x22, 0x31};
        send_hsfz(cfd, OBD_HSFZ_TYPE_DATA, neg, sizeof(neg));
    }

    close(cfd);
    return NULL;
}

static void test_hsfz_loopback(void) {
    MockGw gw;
    struct sockaddr_in sa;
    socklen_t slen = sizeof(sa);
    pthread_t th;
    int fd, err = 0;
    uint8_t reply[64];
    uint8_t nrc = 0;
    unsigned pend = 0;
    volatile sig_atomic_t running = 1;

    gw.listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(gw.listen_fd >= 0);
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    assert(inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr) == 1);
    sa.sin_port = 0;
    assert(bind(gw.listen_fd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    assert(listen(gw.listen_fd, 1) == 0);
    assert(getsockname(gw.listen_fd, (struct sockaddr *)&sa, &slen) == 0);
    gw.port = ntohs(sa.sin_port);

    assert(pthread_create(&th, NULL, mock_gw_thread, &gw) == 0);

    fd = obd_hsfz_connect("127.0.0.1", gw.port, 1500, &running, &err);
    assert(fd >= 0);

    /* Read-only DID 4205 with keepalive + pending */
    {
        const uint8_t req[3] = {0x22, 0x42, 0x05};
        int r = obd_hsfz_exchange(fd, 0x12, req, 3, reply, sizeof(reply), 1500, &nrc, &pend, &running);
        assert(r == 5 && reply[0] == 0x62 && reply[3] == 0x32 && reply[4] == 0x80 && pend == 1);
    }

    /* Negative NRC 0x31 */
    {
        const uint8_t req[3] = {0x22, 0x99, 0x99};
        int r = obd_hsfz_exchange(fd, 0x12, req, 3, reply, sizeof(reply), 1500, &nrc, &pend, &running);
        assert(r == OBD_ERR_NRC && nrc == 0x31);
    }

    /* Refused write request never hits the wire */
    {
        const uint8_t bad[4] = {0x14, 0xFF, 0xFF, 0xFF};
        int r = obd_hsfz_exchange(fd, 0x12, bad, 4, reply, sizeof(reply), 1500, &nrc, &pend, &running);
        assert(r == OBD_ERR_LINK);
    }

    close(fd);
    pthread_join(th, NULL);
    close(gw.listen_fd);
}

int main(void) {
    test_readonly_allowlist();
    test_most_frame_and_parse();
    test_decoders();
    test_hsfz_loopback();
    printf("test_obd_probe: ALL PASSED\n");
    return 0;
}
