#ifndef CARPLAY_HUD_STORAGE_HPP
#define CARPLAY_HUD_STORAGE_HPP

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "hud_config.h"

#ifndef CHUD_DATA_DIR
#define CHUD_DATA_DIR "/var/local/data/CarPlayHudApp"
#endif
#ifndef CHUD_PLUGIN_DIR
#define CHUD_PLUGIN_DIR "/opt/hmi/data/ro/Plugins/CarPlayHudApp"
#endif

namespace chud {

const int  kCrashGuardMax = 3;
const long kStableAfterS  = 120;
const long kLogMaxBytes   = 256L * 1024L;

inline long monoSec() {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) return static_cast<long>(ts.tv_sec);
    return static_cast<long>(time(NULL));
}

inline bool fileExists(const char* path) {
    struct stat st;
    return path && stat(path, &st) == 0;
}

inline void ensureDir(const char* dir) {
    if (!dir || !dir[0]) return;
    mkdir("/var/local/data", 0755);
    mkdir(dir, 0755);
}

inline void hlog(const char* dataDir, const char* fmt, ...) {
    if (!dataDir || !dataDir[0]) return;
    char path[256];
    snprintf(path, sizeof(path), "%s/carplay-hud-app.log", dataDir);
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size > kLogMaxBytes) {
        char oldPath[256];
        snprintf(oldPath, sizeof(oldPath), "%s/carplay-hud-app.old.log", dataDir);
        rename(path, oldPath);
    }
    ensureDir(dataDir);
    FILE* f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "[%ld] ", monoSec());
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

inline bool readSmallFile(const char* path, char* buf, size_t cap) {
    if (!buf || cap == 0) return false;
    buf[0] = '\0';
    FILE* f = fopen(path, "r");
    if (!f) return false;
    size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = '\0';
    return true;
}

inline bool writeFileAtomically(const char* dataDir, const char* path, const char* text, bool doSync) {
    if (!path || !text) return false;
    char tmp[280];
    int n = snprintf(tmp, sizeof(tmp), "%s.new", path);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(tmp)) return false;
    ensureDir(dataDir);
    FILE* f = fopen(tmp, "w");
    if (!f) return false;
    fputs(text, f);
    fflush(f);
    if (doSync) fsync(fileno(f));
    fclose(f);
    return rename(tmp, path) == 0;
}

inline bool loadHudConfigFile(const char* path, HudConfig& cfg) {
    hud_config_set_defaults(&cfg);
    char buf[1024];
    if (!readSmallFile(path, buf, sizeof(buf))) return false;
    hud_config_parse_text(&cfg, buf);
    hud_config_sanitize(&cfg);
    return true;
}

inline bool saveHudConfigFile(const char* dataDir, const char* path, const HudConfig& cfg) {
    char buf[512];
    if (hud_config_format_text(&cfg, buf, sizeof(buf)) < 0) return false;
    return writeFileAtomically(dataDir, path, buf, true);
}

// Crash guard identical in policy to GaugeApp: 3 HMI starts without 120s stability
// auto-disables this plugin (without affecting HmiMain3D or hud_bridge).
inline bool crashGuardAllows(const char* dataDir) {
    char guardPath[256];
    snprintf(guardPath, sizeof(guardPath), "%s/app-guard", dataDir);
    int fails = 0;
    char buf[64];
    if (readSmallFile(guardPath, buf, sizeof(buf))) {
        fails = atoi(buf);
        if (fails < 0) fails = 0;
    }
    if (fails >= kCrashGuardMax) {
        hlog(dataDir, "crash guard tripped (%d starts without %lds stability); staying disabled", fails, kStableAfterS);
        return false;
    }
    char out[32];
    snprintf(out, sizeof(out), "%d\n", fails + 1);
    writeFileAtomically(dataDir, guardPath, out, true);
    return true;
}

inline void crashGuardClear(const char* dataDir) {
    char guardPath[256];
    snprintf(guardPath, sizeof(guardPath), "%s/app-guard", dataDir);
    unlink(guardPath);
}

} // namespace chud

#endif // CARPLAY_HUD_STORAGE_HPP
