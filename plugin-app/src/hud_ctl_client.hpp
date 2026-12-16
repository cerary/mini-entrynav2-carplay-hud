#ifndef CARPLAY_HUD_CTL_CLIENT_HPP
#define CARPLAY_HUD_CTL_CLIENT_HPP

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "hud_config.h"

namespace chud {

struct BridgeStatus {
    bool     online;
    char     ver[24];
    bool     hud_open;
    uint16_t dev;
    bool     oem_active;
    bool     oem_seen;
    uint32_t oem_rx;
    uint8_t  rs;
    uint16_t man_cnt;
    uint32_t rx5201;
    uint32_t rx5202;
    uint32_t rx5204;
    int      err_streak;
    int      preview_sec;
    bool     c01_ok;
    uint16_t c01;
    HudConfig cfg;

    BridgeStatus() { clear(); }
    void clear() {
        online = false;
        ver[0] = '\0';
        hud_open = false;
        dev = 0;
        oem_active = false;
        oem_seen = false;
        oem_rx = 0;
        rs = 0;
        man_cnt = 0;
        rx5201 = 0;
        rx5202 = 0;
        rx5204 = 0;
        err_streak = 0;
        preview_sec = 0;
        c01_ok = false;
        c01 = 0;
        hud_config_set_defaults(&cfg);
    }
};

inline bool parseStatusLine(const char* line, BridgeStatus& out) {
    out.clear();
    if (!line || strncmp(line, "OK", 2) != 0) return false;
    out.online = true;
    hud_config_parse_text(&out.cfg, line + 2);

    const char* p = line + 2;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        char key[32];
        char val[48];
        size_t ki = 0, vi = 0;
        while (*p && *p != '=' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
            if (ki + 1 < sizeof(key)) key[ki++] = *p;
            p++;
        }
        key[ki] = '\0';
        if (*p == '=') {
            p++;
            while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
                if (vi + 1 < sizeof(val)) val[vi++] = *p;
                p++;
            }
            val[vi] = '\0';
            if (strcmp(key, "ver") == 0) {
                snprintf(out.ver, sizeof(out.ver), "%s", val);
            } else if (strcmp(key, "hud_open") == 0) {
                out.hud_open = (strtol(val, NULL, 0) != 0);
            } else if (strcmp(key, "dev") == 0) {
                out.dev = static_cast<uint16_t>(strtoul(val, NULL, 0));
            } else if (strcmp(key, "oem_active") == 0) {
                out.oem_active = (strtol(val, NULL, 0) != 0);
            } else if (strcmp(key, "oem_seen") == 0) {
                out.oem_seen = (strtol(val, NULL, 0) != 0);
            } else if (strcmp(key, "oem_rx") == 0) {
                out.oem_rx = static_cast<uint32_t>(strtoul(val, NULL, 0));
            } else if (strcmp(key, "rs") == 0) {
                out.rs = static_cast<uint8_t>(strtoul(val, NULL, 0));
            } else if (strcmp(key, "man_cnt") == 0) {
                out.man_cnt = static_cast<uint16_t>(strtoul(val, NULL, 0));
            } else if (strcmp(key, "rx5201") == 0) {
                out.rx5201 = static_cast<uint32_t>(strtoul(val, NULL, 0));
            } else if (strcmp(key, "rx5202") == 0) {
                out.rx5202 = static_cast<uint32_t>(strtoul(val, NULL, 0));
            } else if (strcmp(key, "rx5204") == 0) {
                out.rx5204 = static_cast<uint32_t>(strtoul(val, NULL, 0));
            } else if (strcmp(key, "err_streak") == 0) {
                out.err_streak = static_cast<int>(strtol(val, NULL, 0));
            } else if (strcmp(key, "preview") == 0) {
                out.preview_sec = static_cast<int>(strtol(val, NULL, 0));
            } else if (strcmp(key, "c01_ok") == 0) {
                out.c01_ok = (strtol(val, NULL, 0) != 0);
            } else if (strcmp(key, "c01") == 0) {
                out.c01 = static_cast<uint16_t>(strtoul(val, NULL, 0));
            }
        }
    }
    return true;
}

// Strictly bounded non-blocking request/response over Unix stream socket.
// Never stalls HmiMain3D: total wait capped at timeoutMs (default 30 ms).
inline bool sendCtlCommand(const char* sockPath, const char* cmdLine,
                           char* respBuf, size_t respCap, int timeoutMs = 30) {
    if (!sockPath || !sockPath[0] || !cmdLine || !respBuf || respCap < 4) return false;
    respBuf[0] = '\0';

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sockPath);

    int crc = connect(fd, reinterpret_cast<const struct sockaddr*>(&addr), sizeof(addr));
    if (crc < 0) {
        if (errno != EINPROGRESS && errno != EAGAIN) {
            close(fd);
            return false;
        }
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        if (poll(&pfd, 1, timeoutMs) <= 0 || !(pfd.revents & POLLOUT)) {
            close(fd);
            return false;
        }
        int so_err = 0;
        socklen_t slen = sizeof(so_err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) != 0 || so_err != 0) {
            close(fd);
            return false;
        }
    }

    size_t clen = strlen(cmdLine);
    int sendFlags = 0;
#ifdef MSG_NOSIGNAL
    sendFlags |= MSG_NOSIGNAL;
#endif
    ssize_t wn = send(fd, cmdLine, clen, sendFlags | MSG_DONTWAIT);
    if (wn != static_cast<ssize_t>(clen)) {
        close(fd);
        return false;
    }

    size_t used = 0;
    struct timespec ts_now;
    clock_gettime(CLOCK_MONOTONIC, &ts_now);
    uint64_t deadline = static_cast<uint64_t>(ts_now.tv_sec) * 1000ULL +
                        static_cast<uint64_t>(ts_now.tv_nsec) / 1000000ULL +
                        static_cast<uint64_t>(timeoutMs > 0 ? timeoutMs : 1);
    while (used + 1 < respCap) {
        clock_gettime(CLOCK_MONOTONIC, &ts_now);
        uint64_t now = static_cast<uint64_t>(ts_now.tv_sec) * 1000ULL +
                       static_cast<uint64_t>(ts_now.tv_nsec) / 1000000ULL;
        if (now >= deadline) break;
        int rem = static_cast<int>(deadline - now);
        struct pollfd rpfd;
        rpfd.fd = fd;
        rpfd.events = POLLIN;
        rpfd.revents = 0;
        int prc = poll(&rpfd, 1, rem);
        if (prc < 0 && errno == EINTR) continue;
        if (prc <= 0 || !(rpfd.revents & (POLLIN | POLLHUP))) break;
        bool eof_or_nl = false;
        while (used + 1 < respCap) {
            ssize_t rn = recv(fd, respBuf + used, respCap - 1 - used, MSG_DONTWAIT);
            if (rn > 0) {
                used += static_cast<size_t>(rn);
                if (memchr(respBuf, '\n', used) != NULL) { eof_or_nl = true; break; }
            } else if (rn == 0) {
                eof_or_nl = true;
                break;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            } else if (errno == EINTR) {
                continue;
            } else {
                eof_or_nl = true;
                break;
            }
        }
        if (eof_or_nl) break;
    }
    respBuf[used] = '\0';
    close(fd);
    return used > 0;
}

inline bool ctlQueryStatus(const char* sockPath, BridgeStatus& out) {
    char resp[768];
    if (!sendCtlCommand(sockPath, "GET_STATUS\n", resp, sizeof(resp))) {
        out.clear();
        return false;
    }
    return parseStatusLine(resp, out);
}

inline bool ctlPushConfig(const char* sockPath, const HudConfig& cfg, BridgeStatus& out) {
    HudConfig s = cfg;
    hud_config_sanitize(&s);
    char cmd[320];
    snprintf(cmd, sizeof(cmd),
             "SET enabled=%u show_lanes=%u show_street=%u show_distance=%u "
             "oem_yield=%u force_ascii=%u layout_mode=%u primary_color=%u "
             "dim_color=%u arc_poly_compat=%u\n",
             static_cast<unsigned>(s.enabled),
             static_cast<unsigned>(s.show_lanes),
             static_cast<unsigned>(s.show_street),
             static_cast<unsigned>(s.show_distance),
             static_cast<unsigned>(s.oem_yield),
             static_cast<unsigned>(s.force_ascii),
             static_cast<unsigned>(s.layout_mode),
             static_cast<unsigned>(s.primary_color),
             static_cast<unsigned>(s.dim_color),
             static_cast<unsigned>(s.arc_poly_compat));
    char resp[768];
    if (!sendCtlCommand(sockPath, cmd, resp, sizeof(resp))) {
        out.clear();
        return false;
    }
    return parseStatusLine(resp, out);
}

} // namespace chud

#endif // CARPLAY_HUD_CTL_CLIENT_HPP
