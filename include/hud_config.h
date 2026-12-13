#ifndef HUD_CONFIG_H
#define HUD_CONFIG_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUD_CONFIG_DIR_DEFAULT  "/var/local/data/CarPlayHudApp"
#define HUD_CONFIG_PATH_DEFAULT "/var/local/data/CarPlayHudApp/hud.conf"
#define HUD_CTL_SOCK_PATH       "/tmp/hud_ctl.sock"

/* Layout modes for GuidingIcon (120x72) + LaneGuidance (184x17) */
#define HUD_LAYOUT_COMPOSITE    0   /* Top 27px lanes + bottom 45px arrow inside GuidingIcon */
#define HUD_LAYOUT_SPLIT        1   /* Dedicated 1.LaneGuidance (184x17) + full 72px GuidingIcon */
#define HUD_LAYOUT_MINIMAL      2   /* Arrow only (hide lanes), full 72px GuidingIcon */

/* Real-car + apnnavc verified OEM palette on MINI F56 EntryNav2 MOST FBlock 0x82/0x00:
 *   0x01: disallowed as fill (<= 1 rejected by DisplayImageAddPolygon/Circle)
 *   0x02: OEM green (ID4 road outline / stFcHud_Road)
 *   0x03: OEM grey  (ID4 lane BG / default dim_color)
 *   0x04: pure white (stL6HUD_* arrows & roundabouts / default primary_color)
 *   0x05: green (ID5 highlight pair of 0x02)
 *   0x06: white (ID4 exit arrow, duplicates 0x04 on MINI F56)
 *   0x07: bright white (ID5 pair of 0x06)
 *   0x08: dark grey (ID5 pair of 0x03)
 *   0x09 / 0x0A: black/transparent cutout mask (invisible when drawn standalone; rejected)
 *   0x0B: classic orange (stL6HUD_*Warning* / MarkFlag)
 * dim_color == 0 hides secondary/non-recommended roads and lane branches. */
#define HUD_COLOR_MIN           2
#define HUD_COLOR_MAX           11

static inline int hud_color_is_valid_visible(long v) {
    return (v >= HUD_COLOR_MIN && v <= HUD_COLOR_MAX && v != 9 && v != 10);
}

typedef struct {
    uint8_t enabled;          /* 1 = projection enabled (default), 0 = release HUD */
    uint8_t show_lanes;       /* 1 = display lane guidance (default), 0 = hide */
    uint8_t show_street;      /* 1 = display ComingStreet (default), 0 = hide */
    uint8_t show_distance;    /* 1 = display Distance + Unit (default), 0 = hide */
    uint8_t oem_yield;        /* 1 = honor apnl6 OEM yield events (default), 0 = ignore */
    uint8_t force_ascii;      /* 0 = auto UTF-16BE CJK (default), 1 = ASCII only */
    uint8_t layout_mode;      /* 0 = composite (default), 1 = split, 2 = minimal */
    uint8_t primary_color;    /* visible OEM slot {2..8, 11}; default 4 (pure white) */
    uint8_t dim_color;        /* 0 (hide) or visible OEM slot {2..8, 11}; default 3 (grey) */
    uint8_t arc_poly_compat;  /* 0 = native smooth 0x021E arcs (default), 1 = poly-approx >4 */
} HudConfig;

static inline void hud_config_set_defaults(HudConfig *cfg) {
    if (!cfg) return;
    cfg->enabled         = 1;
    cfg->show_lanes      = 1;
    cfg->show_street     = 1;
    cfg->show_distance   = 1;
    cfg->oem_yield       = 1;
    cfg->force_ascii     = 0;
    cfg->layout_mode     = HUD_LAYOUT_COMPOSITE;
    cfg->primary_color   = 4; /* HUD_COLOR_WHITE */
    cfg->dim_color       = 3; /* HUD_COLOR_DIM */
    cfg->arc_poly_compat = 0;
}

static inline void hud_config_sanitize(HudConfig *cfg) {
    if (!cfg) return;
    cfg->enabled         = cfg->enabled ? 1 : 0;
    cfg->show_lanes      = cfg->show_lanes ? 1 : 0;
    cfg->show_street     = cfg->show_street ? 1 : 0;
    cfg->show_distance   = cfg->show_distance ? 1 : 0;
    cfg->oem_yield       = cfg->oem_yield ? 1 : 0;
    cfg->force_ascii     = cfg->force_ascii ? 1 : 0;
    if (cfg->layout_mode > HUD_LAYOUT_MINIMAL) {
        cfg->layout_mode = HUD_LAYOUT_COMPOSITE;
    }
    if (!hud_color_is_valid_visible(cfg->primary_color)) {
        cfg->primary_color = 4;
    }
    if (cfg->dim_color != 0 && !hud_color_is_valid_visible(cfg->dim_color)) {
        cfg->dim_color = 3;
    }
    cfg->arc_poly_compat = cfg->arc_poly_compat ? 1 : 0;
}

static inline int hud_config_apply_kv(HudConfig *cfg, const char *key, const char *val) {
    if (!cfg || !key || !val || !val[0]) return 0;
    char *endp = NULL;
    long v = strtol(val, &endp, 0);
    if (endp == val) return 0;

    if (strcmp(key, "enabled") == 0) {
        cfg->enabled = (v != 0) ? 1 : 0;
    } else if (strcmp(key, "show_lanes") == 0) {
        cfg->show_lanes = (v != 0) ? 1 : 0;
    } else if (strcmp(key, "show_street") == 0) {
        cfg->show_street = (v != 0) ? 1 : 0;
    } else if (strcmp(key, "show_distance") == 0) {
        cfg->show_distance = (v != 0) ? 1 : 0;
    } else if (strcmp(key, "oem_yield") == 0) {
        cfg->oem_yield = (v != 0) ? 1 : 0;
    } else if (strcmp(key, "force_ascii") == 0) {
        cfg->force_ascii = (v != 0) ? 1 : 0;
    } else if (strcmp(key, "layout_mode") == 0) {
        if (v < HUD_LAYOUT_COMPOSITE || v > HUD_LAYOUT_MINIMAL) return 0;
        cfg->layout_mode = (uint8_t)v;
    } else if (strcmp(key, "primary_color") == 0) {
        if (!hud_color_is_valid_visible(v)) return 0;
        cfg->primary_color = (uint8_t)v;
    } else if (strcmp(key, "dim_color") == 0) {
        if (v != 0 && !hud_color_is_valid_visible(v)) return 0;
        cfg->dim_color = (uint8_t)v;
    } else if (strcmp(key, "arc_poly_compat") == 0) {
        cfg->arc_poly_compat = (v != 0) ? 1 : 0;
    } else {
        return 0;
    }
    hud_config_sanitize(cfg);
    return 1;
}

static inline int hud_config_parse_text(HudConfig *cfg, const char *text) {
    if (!cfg || !text) return 0;
    int applied = 0;
    const char *p = text;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        if (*p == '#') {
            while (*p && *p != '\n') p++;
            continue;
        }
        char key[32];
        char val[32];
        size_t ki = 0, vi = 0;
        while (*p && *p != '=' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
            if (ki + 1 < sizeof(key)) key[ki++] = *p;
            p++;
        }
        key[ki] = '\0';
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '=') {
            p++;
            while (*p == ' ' || *p == '\t') p++;
            while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '#') {
                if (vi + 1 < sizeof(val)) val[vi++] = *p;
                p++;
            }
            val[vi] = '\0';
            if (hud_config_apply_kv(cfg, key, val)) applied++;
        }
        while (*p && *p != '\n' && *p != ' ' && *p != '\t') p++;
    }
    hud_config_sanitize(cfg);
    return applied;
}

static inline int hud_config_format_text(const HudConfig *cfg, char *out, size_t cap) {
    if (!cfg || !out || cap == 0) return -1;
    HudConfig s = *cfg;
    hud_config_sanitize(&s);
    int n = snprintf(out, cap,
                     "enabled=%u\n"
                     "show_lanes=%u\n"
                     "show_street=%u\n"
                     "show_distance=%u\n"
                     "oem_yield=%u\n"
                     "force_ascii=%u\n"
                     "layout_mode=%u\n"
                     "primary_color=%u\n"
                     "dim_color=%u\n"
                     "arc_poly_compat=%u\n",
                     (unsigned)s.enabled,
                     (unsigned)s.show_lanes,
                     (unsigned)s.show_street,
                     (unsigned)s.show_distance,
                     (unsigned)s.oem_yield,
                     (unsigned)s.force_ascii,
                     (unsigned)s.layout_mode,
                     (unsigned)s.primary_color,
                     (unsigned)s.dim_color,
                     (unsigned)s.arc_poly_compat);
    return (n > 0 && (size_t)n < cap) ? n : -1;
}

#ifdef __cplusplus
}
#endif

#endif /* HUD_CONFIG_H */
