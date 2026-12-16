#define _POSIX_C_SOURCE 200809L
#include "obd_proto.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

int obd_is_readonly_req(const uint8_t *req, size_t len) {
    if (!req || len < 2) {
        return 0;
    }
    if (req[0] == 0x01u && len == 2) {
        return 1;
    }
    if (req[0] == 0x22u && len == 3) {
        return 1;
    }
    if (req[0] == 0x19u && len == 3 && (req[1] == 0x01u || req[1] == 0x02u)) {
        return 1;
    }
    return 0;
}

uint64_t obd_mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

void obd_format_hex(const uint8_t *buf, size_t len, char *out, size_t out_cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t pos = 0;
    size_t i;
    if (!out || out_cap == 0) {
        return;
    }
    out[0] = '\0';
    if (!buf || len == 0) {
        return;
    }
    for (i = 0; i < len; ++i) {
        size_t need = (i > 0 ? 3u : 2u) + 1u;
        if (pos + need > out_cap) {
            if (pos + 4u <= out_cap) {
                memcpy(out + pos, "...", 4);
            }
            break;
        }
        if (i > 0) {
            out[pos++] = ' ';
        }
        out[pos++] = hex[(buf[i] >> 4) & 0x0Fu];
        out[pos++] = hex[buf[i] & 0x0Fu];
        out[pos] = '\0';
    }
}

size_t obd_most_frame(uint8_t ecu, const uint8_t *req, size_t req_len,
                      uint8_t *out, size_t out_cap) {
    if (!obd_is_readonly_req(req, req_len) || !out || 9u + req_len > out_cap || req_len > 0xFFFFu) {
        return 0;
    }
    out[0] = (uint8_t)OBD_MOST_SOURCE_HU;
    out[1] = (uint8_t)OBD_MOST_INST;
    out[2] = 0x31u;
    out[3] = 0x01u;
    out[4] = (uint8_t)(OBD_MOST_ROUTINE_DIAG >> 8);
    out[5] = (uint8_t)(OBD_MOST_ROUTINE_DIAG & 0xFFu);
    out[6] = ecu;
    out[7] = (uint8_t)(req_len >> 8);
    out[8] = (uint8_t)(req_len & 0xFFu);
    memcpy(out + 9, req, req_len);
    return 9u + req_len;
}

int obd_most_parse(const uint8_t *msg, size_t msg_len,
                   const uint8_t **inner_out, size_t *inner_len_out,
                   uint8_t *nrc_out) {
    size_t inner_len;
    if (!msg) {
        return 0;
    }
    if (msg_len >= 5u && msg[2] == 0x7Fu && msg[3] == 0x31u) {
        if (nrc_out) {
            *nrc_out = msg[4];
        }
        return OBD_ERR_NRC;
    }
    if (msg_len < 9u || msg[2] != 0x71u || msg[3] != 0x01u ||
        msg[4] != (uint8_t)(OBD_MOST_ROUTINE_DIAG >> 8) ||
        msg[5] != (uint8_t)(OBD_MOST_ROUTINE_DIAG & 0xFFu)) {
        return 0;
    }
    inner_len = ((size_t)msg[7] << 8) | (size_t)msg[8];
    if (inner_len > msg_len - 9u) {
        return 0;
    }
    if (inner_out) {
        *inner_out = msg + 9;
    }
    if (inner_len_out) {
        *inner_len_out = inner_len;
    }
    return 1;
}

static int poll_ready(int fd, short events, uint64_t deadline, volatile sig_atomic_t *running) {
    while (!running || *running) {
        uint64_t now = obd_mono_ms();
        struct pollfd pfd;
        int rc;
        if (now >= deadline) {
            return 0;
        }
        pfd.fd = fd;
        pfd.events = events;
        pfd.revents = 0;
        rc = poll(&pfd, 1, (int)(deadline - now));
        if (rc < 0 && errno == EINTR) {
            continue;
        }
        if (rc <= 0) {
            return 0;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            if (events == POLLIN && (pfd.revents & POLLIN)) {
                return 1;
            }
            return -1;
        }
        return (pfd.revents & events) ? 1 : 0;
    }
    return 0;
}

static int tcp_transfer(int fd, uint8_t *buf, size_t n, int sending,
                        uint64_t deadline, volatile sig_atomic_t *running) {
    while (n > 0 && (!running || *running)) {
        int r = poll_ready(fd, sending ? POLLOUT : POLLIN, deadline, running);
        ssize_t k;
        if (r == 0) {
            return OBD_ERR_TIMEOUT;
        }
        if (r < 0) {
            return OBD_ERR_LINK;
        }
        k = sending ? send(fd, buf, n, MSG_NOSIGNAL) : recv(fd, buf, n, 0);
        if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            continue;
        }
        if (k <= 0) {
            return OBD_ERR_LINK;
        }
        buf += (size_t)k;
        n -= (size_t)k;
    }
    return n == 0 ? 1 : OBD_ERR_TIMEOUT;
}

static void parse_diag_ident_ascii(const uint8_t *payload, size_t len, ObdGatewayHit *hit) {
    size_t i;
    size_t out_pos = 0;
    hit->diag_adr[0] = '\0';
    hit->info[0] = '\0';
    for (i = 0; i < len && out_pos + 1 < sizeof(hit->info); ++i) {
        uint8_t c = payload[i];
        if (c >= 32 && c <= 126) {
            hit->info[out_pos++] = (char)c;
        } else if (out_pos > 0 && hit->info[out_pos - 1] != ' ') {
            hit->info[out_pos++] = ' ';
        }
    }
    hit->info[out_pos] = '\0';
    for (i = 0; i + 7 <= len; ++i) {
        if (memcmp(payload + i, "DIAGADR", 7) == 0) {
            size_t j = 0;
            size_t p = i + 7;
            while (p < len && j + 1 < sizeof(hit->diag_adr) && isxdigit((unsigned char)payload[p])) {
                hit->diag_adr[j++] = (char)toupper((unsigned char)payload[p++]);
            }
            hit->diag_adr[j] = '\0';
            break;
        }
    }
}

int obd_hsfz_discover(const char *bcast_ip, uint16_t udp_port,
                      unsigned timeout_ms,
                      ObdGatewayHit *hits, size_t max_hits,
                      int *errno_out) {
    static const uint8_t query[6] = {0, 0, 0, 0, 0, 0x11};
    const char *target_ip = (bcast_ip && bcast_ip[0]) ? bcast_ip : "169.254.255.255";
    uint16_t port = udp_port ? udp_port : (uint16_t)OBD_HSFZ_UDP_PORT;
    struct sockaddr_in dest;
    int fd;
    int enable = 1;
    int count = 0;
    uint64_t deadline;

    if (errno_out) {
        *errno_out = 0;
    }
    memset(&dest, 0, sizeof(dest));
    dest.sin_family = AF_INET;
    dest.sin_port = htons(port);
    if (inet_pton(AF_INET, target_ip, &dest.sin_addr) != 1) {
        if (errno_out) {
            *errno_out = EINVAL;
        }
        return -1;
    }

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        if (errno_out) {
            *errno_out = errno;
        }
        return -1;
    }
    if (setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &enable, sizeof(enable)) != 0 ||
        fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
        if (errno_out) {
            *errno_out = errno;
        }
        close(fd);
        return -1;
    }
    if (sendto(fd, query, sizeof(query), 0, (struct sockaddr *)&dest, sizeof(dest)) != (ssize_t)sizeof(query)) {
        if (errno_out) {
            *errno_out = errno;
        }
        close(fd);
        return -1;
    }

    deadline = obd_mono_ms() + (timeout_ms ? timeout_ms : 1200u);
    while (count < (int)max_hits) {
        int r = poll_ready(fd, POLLIN, deadline, NULL);
        uint8_t reply[1024];
        struct sockaddr_in sender;
        socklen_t slen = sizeof(sender);
        ssize_t n;
        char ip_buf[16];
        int dup = 0;
        int i;
        if (r <= 0) {
            break;
        }
        n = recvfrom(fd, reply, sizeof(reply), 0, (struct sockaddr *)&sender, &slen);
        if (n < 6 || sender.sin_family != AF_INET) {
            continue;
        }
        if (reply[4] != 0 || reply[5] != 0x11) {
            continue;
        }
        if (!inet_ntop(AF_INET, &sender.sin_addr, ip_buf, sizeof(ip_buf))) {
            continue;
        }
        for (i = 0; i < count; ++i) {
            if (strcmp(hits[i].ip, ip_buf) == 0) {
                dup = 1;
                break;
            }
        }
        if (dup) {
            continue;
        }
        memset(&hits[count], 0, sizeof(hits[count]));
        strncpy(hits[count].ip, ip_buf, sizeof(hits[count].ip) - 1);
        parse_diag_ident_ascii(reply + 6, (size_t)(n - 6), &hits[count]);
        count++;
    }
    close(fd);
    return count;
}

int obd_hsfz_connect(const char *host, uint16_t tcp_port,
                     unsigned timeout_ms,
                     volatile sig_atomic_t *running,
                     int *errno_out) {
    struct sockaddr_in addr;
    int fd;
    int nodelay = 1;
    int so_err = 0;
    socklen_t len = sizeof(so_err);
    uint64_t deadline;
    int r;

    if (errno_out) {
        *errno_out = 0;
    }
    if (!host || !host[0]) {
        if (errno_out) {
            *errno_out = EINVAL;
        }
        return -1;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(tcp_port ? tcp_port : (uint16_t)OBD_HSFZ_TCP_PORT);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        if (errno_out) {
            *errno_out = EINVAL;
        }
        return -1;
    }
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        if (errno_out) {
            *errno_out = errno;
        }
        return -1;
    }
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    if (fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
        if (errno_out) {
            *errno_out = errno;
        }
        close(fd);
        return -1;
    }
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 && errno != EINPROGRESS) {
        if (errno_out) {
            *errno_out = errno;
        }
        close(fd);
        return -1;
    }
    deadline = obd_mono_ms() + (timeout_ms ? timeout_ms : 1500u);
    r = poll_ready(fd, POLLOUT, deadline, running);
    if (r == 0) {
        if (errno_out) {
            *errno_out = ETIMEDOUT;
        }
        close(fd);
        return -1;
    }
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &len) != 0 || so_err != 0) {
        if (errno_out) {
            *errno_out = so_err ? so_err : errno;
        }
        close(fd);
        return -1;
    }
    return fd;
}

int obd_hsfz_exchange(int fd, uint8_t ecu,
                      const uint8_t *req, size_t req_len,
                      uint8_t *reply, size_t reply_cap,
                      unsigned timeout_ms,
                      uint8_t *nrc_out,
                      unsigned *pending_count_out,
                      volatile sig_atomic_t *running) {
    uint8_t tx[64];
    uint32_t payload_len;
    uint64_t deadline;
    unsigned frames = 0;

    if (nrc_out) {
        *nrc_out = 0;
    }
    if (pending_count_out) {
        *pending_count_out = 0;
    }
    if (fd < 0 || !obd_is_readonly_req(req, req_len) || 8u + req_len > sizeof(tx)) {
        return OBD_ERR_LINK;
    }

    payload_len = (uint32_t)(2u + req_len);
    tx[0] = (uint8_t)(payload_len >> 24);
    tx[1] = (uint8_t)(payload_len >> 16);
    tx[2] = (uint8_t)(payload_len >> 8);
    tx[3] = (uint8_t)(payload_len & 0xFFu);
    tx[4] = (uint8_t)(OBD_HSFZ_TYPE_DATA >> 8);
    tx[5] = (uint8_t)(OBD_HSFZ_TYPE_DATA & 0xFFu);
    tx[6] = (uint8_t)OBD_HSFZ_TESTER_ADDR;
    tx[7] = ecu;
    memcpy(tx + 8, req, req_len);

    deadline = obd_mono_ms() + (timeout_ms ? timeout_ms : 1500u);
    {
        int sr = tcp_transfer(fd, tx, 8u + req_len, 1, deadline, running);
        if (sr != 1) {
            return sr;
        }
    }

    while (frames < 64u && (!running || *running)) {
        uint8_t hdr[6];
        uint32_t flen;
        uint16_t ftype;
        uint8_t body[4096];
        int rr;

        frames++;
        rr = tcp_transfer(fd, hdr, sizeof(hdr), 0, deadline, running);
        if (rr != 1) {
            return rr;
        }
        flen = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) |
               ((uint32_t)hdr[2] << 8) | (uint32_t)hdr[3];
        ftype = (uint16_t)(((uint16_t)hdr[4] << 8) | hdr[5]);
        if (flen > sizeof(body)) {
            return OBD_ERR_LINK;
        }
        if (flen > 0) {
            rr = tcp_transfer(fd, body, flen, 0, deadline, running);
            if (rr != 1) {
                return rr;
            }
        }

        if (ftype == OBD_HSFZ_TYPE_ALIVE_REQ) {
            uint8_t alive[8] = {0, 0, 0, 2, 0, (uint8_t)OBD_HSFZ_TYPE_ALIVE_RSP, 0, (uint8_t)OBD_HSFZ_TESTER_ADDR};
            if (tcp_transfer(fd, alive, sizeof(alive), 1, deadline, running) != 1) {
                return OBD_ERR_LINK;
            }
            continue;
        }
        if (ftype == OBD_HSFZ_TYPE_ACK) {
            continue;
        }
        if (ftype != OBD_HSFZ_TYPE_DATA || flen < 3u) {
            continue;
        }
        if (body[0] != ecu || body[1] != (uint8_t)OBD_HSFZ_TESTER_ADDR) {
            continue;
        }
        {
            const uint8_t *uds = body + 2;
            size_t uds_len = (size_t)(flen - 2u);
            if (uds_len >= 3u && uds[0] == 0x7Fu && uds[1] == req[0]) {
                if (uds[2] == 0x78u) {
                    if (pending_count_out) {
                        (*pending_count_out)++;
                    }
                    deadline = obd_mono_ms() + (timeout_ms ? timeout_ms : 1500u);
                    continue;
                }
                if (nrc_out) {
                    *nrc_out = uds[2];
                }
                return OBD_ERR_NRC;
            }
            {
                size_t echo = (req[0] == 0x19u) ? 1u : (req_len - 1u);
                if (uds[0] == (uint8_t)(req[0] + 0x40u) && uds_len >= 1u + echo &&
                    memcmp(uds + 1, req + 1, echo) == 0) {
                    if (uds_len > reply_cap) {
                        return OBD_ERR_LINK;
                    }
                    memcpy(reply, uds, uds_len);
                    return (int)uds_len;
                }
            }
        }
    }
    return OBD_ERR_TIMEOUT;
}

int obd_parse_dtc_list(const uint8_t *reply, size_t reply_len,
                       uint8_t *avail_mask_out,
                       size_t *total_count_out,
                       ObdDtcEntry *entries, size_t max_entries) {
    size_t pos;
    size_t total = 0;
    size_t stored = 0;

    if (!reply || reply_len < 3u || reply[0] != 0x59u || reply[1] != 0x02u) {
        return -1;
    }
    if (avail_mask_out) {
        *avail_mask_out = reply[2];
    }
    for (pos = 3u; pos + 4u <= reply_len; pos += 4u) {
        uint32_t code = ((uint32_t)reply[pos] << 16) |
                        ((uint32_t)reply[pos + 1u] << 8) |
                        (uint32_t)reply[pos + 2u];
        uint8_t status = reply[pos + 3u];
        if (entries && stored < max_entries) {
            entries[stored].code = code;
            entries[stored].status = status;
            stored++;
        }
        total++;
    }
    if (total_count_out) {
        *total_count_out = total;
    }
    return (int)stored;
}

int obd_decode_bmw_did(uint8_t ecu, uint16_t did,
                       const uint8_t *payload, size_t payload_len,
                       double *val_out, char *desc_out, size_t desc_cap) {
    double v = 0.0;
    int ok = 0;
    char scratch[64];
    if (!payload || payload_len == 0) {
        return 0;
    }
    if (!desc_out || desc_cap == 0) {
        desc_out = scratch;
        desc_cap = sizeof(scratch);
    }
    if (ecu == 0x12u) {
        switch (did) {
            case 0x4201u:
                if (payload_len == 2u) {
                    unsigned r = ((unsigned)payload[0] << 8) | payload[1];
                    v = r / 256.0;
                    if (v >= 40.0 && v <= 115.0) {
                        snprintf(desc_out, desc_cap, "%.2f kPa (ambient)", v);
                        ok = 1;
                    }
                }
                break;
            case 0x4205u:
                if (payload_len == 2u) {
                    unsigned r = ((unsigned)payload[0] << 8) | payload[1];
                    v = r / 128.0;
                    if (v >= 20.0 && v <= 450.0) {
                        snprintf(desc_out, desc_cap, "%.2f kPa (boost abs)", v);
                        ok = 1;
                    }
                }
                break;
            case 0x5889u:
                if (payload_len == 2u) {
                    unsigned r = ((unsigned)payload[0] << 8) | payload[1];
                    v = r * 16.0 / 65535.0;
                    if (v >= 0.5 && v <= 2.5) {
                        snprintf(desc_out, desc_cap, "lambda=%.3f (AFR=%.2f)", v, v * 14.7);
                        ok = 1;
                    }
                }
                break;
            case 0x4A49u:
                if (payload_len == 2u) {
                    unsigned r = ((unsigned)payload[0] << 8) | payload[1];
                    if (r != 0xFFFFu) {
                        int16_t s = (int16_t)r;
                        v = s / 10.0;
                        if (v >= -64.0 && v <= 64.0) {
                            snprintf(desc_out, desc_cap, "%.1f deg (ignition)", v);
                            ok = 1;
                        }
                    }
                }
                break;
            case 0x580Fu:
                if (payload_len == 1u && payload[0] != 0xFFu) {
                    v = payload[0] * 0.75 - 48.0;
                    snprintf(desc_out, desc_cap, "%.1f C (IAT)", v);
                    ok = 1;
                }
                break;
            case 0x56D7u:
                if (payload_len == 2u) {
                    unsigned r = ((unsigned)payload[0] << 8) | payload[1];
                    if (r != 0xFFFFu) {
                        v = r / 50.0;
                        if (v >= 0.0 && v <= 500.0) {
                            snprintf(desc_out, desc_cap, "%.1f bar (rail)", v);
                            ok = 1;
                        }
                    }
                }
                break;
            case 0x586Fu:
                if (payload_len == 2u) {
                    unsigned r = ((unsigned)payload[0] << 8) | payload[1];
                    if (r != 0xFFFFu) {
                        v = r / 1000.0;
                        if (v >= 0.0 && v <= 20.0) {
                            snprintf(desc_out, desc_cap, "%.2f bar (oil press)", v);
                            ok = 1;
                        }
                    }
                }
                break;
            case 0x4300u:
                if (payload_len == 2u) {
                    unsigned r = ((unsigned)payload[0] << 8) | payload[1];
                    if (r != 0xFFFFu) {
                        v = r / 10.0 - 273.15;
                        if (v >= -48.0 && v <= 150.0) {
                            snprintf(desc_out, desc_cap, "%.1f C (coolant)", v);
                            ok = 1;
                        }
                    }
                }
                break;
            case 0x5776u:
                if (payload_len == 1u) {
                    v = 98.0 - 7.0 * (payload[0] / 256.0);
                    snprintf(desc_out, desc_cap, "%.1f RON (adapted fuel)", v);
                    ok = 1;
                }
                break;
            default:
                break;
        }
    } else if (ecu == 0x18u) {
        if (did == 0xDA12u && payload_len == 2u) {
            unsigned r = ((unsigned)payload[0] << 8) | payload[1];
            v = (double)r - 48.0;
            if (v >= -48.0 && v <= 180.0) {
                snprintf(desc_out, desc_cap, "%.1f C (EGS trans temp)", v);
                ok = 1;
            }
        }
    }
    if (ok && val_out) {
        *val_out = v;
    }
    return ok;
}

int obd_decode_obd_pid(uint8_t pid,
                       const uint8_t *payload, size_t payload_len,
                       double *val_out, char *desc_out, size_t desc_cap) {
    double v = 0.0;
    int ok = 0;
    unsigned a, b;
    char scratch[64];
    if (!payload || payload_len == 0) {
        return 0;
    }
    if (!desc_out || desc_cap == 0) {
        desc_out = scratch;
        desc_cap = sizeof(scratch);
    }
    a = payload[0];
    b = (payload_len >= 2u) ? payload[1] : 0u;
    switch (pid) {
        case 0x04u:
            v = a * 100.0 / 255.0;
            snprintf(desc_out, desc_cap, "%.1f %% (load)", v);
            ok = 1;
            break;
        case 0x05u:
            v = (double)a - 40.0;
            snprintf(desc_out, desc_cap, "%.0f C (coolant)", v);
            ok = 1;
            break;
        case 0x06u:
        case 0x07u:
            v = a * (100.0 / 128.0) - 100.0;
            snprintf(desc_out, desc_cap, "%+.1f %% (%s)", v, pid == 0x06u ? "STFT B1" : "LTFT B1");
            ok = 1;
            break;
        case 0x0Bu:
            v = (double)a;
            snprintf(desc_out, desc_cap, "%.0f kPa (MAP)", v);
            ok = 1;
            break;
        case 0x0Cu:
            if (payload_len >= 2u) {
                v = ((a << 8) | b) * 0.25;
                snprintf(desc_out, desc_cap, "%.0f rpm", v);
                ok = 1;
            }
            break;
        case 0x0Du:
            v = (double)a;
            snprintf(desc_out, desc_cap, "%.0f km/h", v);
            ok = 1;
            break;
        case 0x0Eu:
            v = a * 0.5 - 64.0;
            snprintf(desc_out, desc_cap, "%.1f deg (timing)", v);
            ok = 1;
            break;
        case 0x0Fu:
            v = (double)a - 40.0;
            snprintf(desc_out, desc_cap, "%.0f C (IAT)", v);
            ok = 1;
            break;
        case 0x10u:
            if (payload_len >= 2u) {
                v = ((a << 8) | b) * 0.01;
                snprintf(desc_out, desc_cap, "%.2f g/s (MAF)", v);
                ok = 1;
            }
            break;
        case 0x11u:
            v = a * 100.0 / 255.0;
            snprintf(desc_out, desc_cap, "%.1f %% (TPS)", v);
            ok = 1;
            break;
        case 0x23u:
            if (payload_len >= 2u) {
                v = ((a << 8) | b) * 0.1;
                snprintf(desc_out, desc_cap, "%.1f bar (rail gauge)", v);
                ok = 1;
            }
            break;
        case 0x33u:
            v = (double)a;
            snprintf(desc_out, desc_cap, "%.0f kPa (baro)", v);
            ok = 1;
            break;
        case 0x3Cu:
            if (payload_len >= 2u) {
                v = ((a << 8) | b) * 0.1 - 40.0;
                snprintf(desc_out, desc_cap, "%.1f C (cat)", v);
                ok = 1;
            }
            break;
        case 0x42u:
            if (payload_len >= 2u) {
                v = ((a << 8) | b) * 0.001;
                snprintf(desc_out, desc_cap, "%.2f V (voltage)", v);
                ok = 1;
            }
            break;
        case 0x44u:
            if (payload_len >= 2u) {
                v = ((a << 8) | b) * (2.0 / 65536.0);
                snprintf(desc_out, desc_cap, "lambda=%.3f (cmd)", v);
                ok = 1;
            }
            break;
        case 0x46u:
            v = (double)a - 40.0;
            snprintf(desc_out, desc_cap, "%.0f C (ambient)", v);
            ok = 1;
            break;
        case 0x5Cu:
            v = (double)a - 40.0;
            snprintf(desc_out, desc_cap, "%.0f C (oil temp)", v);
            ok = 1;
            break;
        case 0x5Eu:
            if (payload_len >= 2u) {
                v = ((a << 8) | b) * 0.05;
                snprintf(desc_out, desc_cap, "%.2f L/h (fuel rate)", v);
                ok = 1;
            }
            break;
        default:
            break;
    }
    if (ok && val_out) {
        *val_out = v;
    }
    return ok;
}
