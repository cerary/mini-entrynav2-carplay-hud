# MINI EntryNav2 CarPlay → OEM Optical MOST HUD (`mini-entrynav2-carplay-hud`)

**Language / 语言：** [简体中文](README.md) | [English](README.en.md)

> **If this project helped or inspired you, please consider giving it a Star ⭐!**
>
> **Sister Project**: Want a native concentric sport instrument cluster on the MINI F56 circular center display (26+ live CDS telemetry metrics including coolant/oil temps, G-force, torque/power, fuel/trip, 0–100 timer & steering angle — no OBD dongle)? Check out **[MINI EntryNav2 JCW Panoramic Sport Gauge (`MINI-EntryNav2-JCW-Gauge`)](https://github.com/cerary/MINI-EntryNav2-JCW-Gauge)** — co-tested long-term alongside this HUD bridge and its native settings app (`CarPlayHudApp`) on the same vehicle.
>
> **Original Work & Noncommercial License**: All pure-C / C++98 core code in this repository is 100% original work written from scratch via real-vehicle captures and protocol analysis. Permitted for personal learning, research, and noncommercial use only — **commercial use is strictly prohibited** (see [LICENSE](LICENSE)).

Real-time **iPhone CarPlay Route Guidance** (vector turn/roundabout/destination icons, exit angles & junction branches, distance/units, UTF-16BE street names, and lane guidance) rendered onto the factory windshield Head-Up Display of **MINI F-series EntryNav2** head units over MOST `FBlock 0x82 / Inst 0x00` (`HUDTerminal`), now paired with a **native MINI center-screen settings PluginApp (`CarPlayHudApp`)** under *MINI Connected Apps* for live in-car toggles, display content, car-calibrated palette selection, layout modes, 5-second windshield previews, and runtime status — no SSH or reboot required.

> **🚗 Vehicle Compatibility Notice**:
> - All layout geometry, `0x021E` arc calibration, optical palette calibration, Asia-region `apnl6` OEM speed-camera/nav yield hooks, native `CarPlayHudApp` PluginApp, and `systemd` templates in this repository are **developed and verified on a 2021 MINI F56 JCW (EntryNav2 ARMv7 Linux 3.12.25 + optical MOST HUD)**.
> - Other BMW / MINI EntryNav2 head units (especially EU/US `EBNavigation`, non-MOST HUD variants, or different firmware revisions) may differ in service names or HUD behavior — **always verify in RAM-only `/tmp` mode first**.
>
> This repository contains only the open-source head-unit core (`carplay-shim.so`, `apnl6-hud-shim.so`, `hud_bridge`, `hud_probe`, `rgd_listen`, `obd_probe`, renderer, native settings PluginApp under `plugin-app/`, unit tests, and deployment templates). It excludes the Android companion APK and proprietary head-unit libraries.
>
> **⚠️ Prerequisites (Read First)**:
> - Everything in this repository (extracting head-unit libraries for cross-linking, uploading binaries, injecting `carplay-shim.so`, installing `CarPlayHudApp`, and managing `systemd` units) **strictly assumes your EntryNav2 head unit already has `root` SSH access enabled over ENET** (alongside working CarPlay and the factory optical MOST HUD).
> - **Due to OEM copyright, security, and compliance considerations, this repository does NOT provide any methods, tools, keys, or guides for unlocking or enabling `root` SSH access on the head unit.** Without existing `root` SSH access to your head unit, you cannot deploy this project.

---

## 1. Real-Vehicle Photos & Vector Render Showcase

### 1. Optical Windshield HUD & Vector Render Showcase

| Optical HUD Close-Up (CJK + Distance + Arrow) | Center CarPlay Navigation Sync | Cockpit View (HUD + Cluster + Center) |
| :---: | :---: | :---: |
| ![OEM HUD Close-Up](docs/realcar_hud_closeup.jpg) | ![CarPlay Center Screen](docs/realcar_carplay_screen.jpg) | ![Real-Car Cockpit View](docs/realcar_hud_cockpit.jpg) |

![EntryNav2 HUD Vector Render Showcase](docs/hud_render_showcase.png)

*Rasterized directly from real `0x021D` polygon and `0x021E` circle/arc draw commands emitted by `hud_render.c` — zero static bitmap assets.*

### 2. Native Center-Screen Settings App (`CarPlayHudApp`)

Installing the optional `CarPlayHudApp` PluginApp adds a native **`CarPlay HUD`** entry under **MINI Connected Apps → Smartphone Apps** (with a custom monochrome pop-up HUD icon sitting cleanly alongside `MINI Stats` and `JCW Gauge`). Every setting applies immediately to the live HUD and persists across reboots:

| MINI Connected Apps Menu (Coexisting with `JCW Gauge`) | Home Screen (Master Toggle, Submenus & Live Status) | Display Content (4 Toggles + 5s Windshield Preview) |
| :---: | :---: | :---: |
| ![MINI Connected Apps Entry](docs/realcar_hud_app_menu.jpg) | ![CarPlay HUD Home Screen](docs/realcar_hud_app_main.jpg) | ![Display Content Settings](docs/realcar_hud_app_content.jpg) |
| **Display Colors (Car-Calibrated Palette + 5s Preview)** | **Display Layout (Composite / OEM Split / Minimal)** | **Status & Maintenance (Live State & Packet Count)** |
| ![Display Colors Settings](docs/realcar_hud_app_colors.jpg) | ![Display Layout Settings](docs/realcar_hud_app_layout.jpg) | ![Status & Maintenance Page](docs/realcar_hud_app_status.jpg) |

*Note: The Status & Maintenance photo shows live online telemetry after reboot (`Online` / `apnl6 hooked` / `HUD: v0.15.3 · persistent`); the home screen photo was taken right before the post-install reboot, so its bottom status line briefly reads offline until `hud_bridge` starts.*

---

## 2. Architecture Principles & Advantages (Apple iAP2 + OEM EntryNav2 Stack)

The input is **Apple iAP2 Route Guidance**; the output is the **native EntryNav2 MOST HUD**. A bridge that maps every right turn to the same icon discards the exit angle. This renderer keeps that angle and can draw the other branches of the junction alongside the chosen one.

### 1. Reading Apple iAP2 Route Guidance directly
- **Compliant Identification & Native Subscription**: `NmeIAP2Message::Encode` patches `0x1D01` (`IdentificationInformation`) with `0x001E RouteGuidanceDisplayComponent` (`0x0000..0x0008` in exact iAP2 order) plus `0x0006` (`0x5200/0x5203`) and `0x0007` (`0x5201/0x5202/0x5204`), then triggers native `ICinemoIAP_StartRouteGuidanceUpdates` upon `0x1D02 IdentificationAccepted` (verified against `libNmeSDK.so`, `libNmeBaseClasses.so`, and `libNmeVfs.so`).
- **Junction and lane geometry**: `0x5201` carries route state, road and destination names, and distance; `0x5202` carries `ManeuverType`, `ExitAngle` (−180° to +180°), `JunctionType`, `JunctionElementAngles[]` and `DrivingSide`; `0x5204` carries each lane’s position, status, directions and highlighted direction. The renderer uses the fields the map app sends; it does not infer missing lanes from video.

### 2. Native Optical MOST HUD Vector Rendering (Verified Against OEM Libraries)
Verified against factory `libVMostAdapter.so`, `libvmostclient.so.1.6.0`, and `libvmostcpp.so.1.6.0`, `hud_render.c` emits native `HUDTerminal` (`FBlock 0x82 / Inst 0x00`, `MHP 0xF1/0x05`) drawing primitives with zero bitmap assets:
- **Continuous-Angle Turns & Junction Context**: Smooth circular-fillet turns rotated by exact `ExitAngle`, paired with `Open V-Chevron` arrowheads and dimmed (`HUD_COLOR_DIM = 3` by default; recolorable or hideable via the in-car settings app) `JunctionElementAngles[]` non-navigated branches.
- **Hardware `0x021E` Arcs & Seamless `0x021D` Polygons**: Aligns strictly with EntryNav2's verified `0x021E` coordinates (`0 = 3 o'clock counter-clockwise`, `0.1°` units) for turn fillets, roundabout base rings (`HUD_CIRCLE_FULL`) and active arcs, U-turn arches, tangent-matched **S-curves** (`HUD_CIRCLE_ARC`) on highway lane changes / offset arrivals, and solid arrival markers (`HUD_CIRCLE_FILLED`), paired with `0x021D` polygons (38–58 vertices verified cleanly on hardware).
- **Three Selectable Display Layouts & Lane Guidance**: Switch live between **Composite** (default — `0x5204` lanes enlarged ~1.6× into the top `27px` band of `1.GuidingIcon` aligned with the distance readout), **OEM Split** (dedicated `1.LaneGuidance` strip + full-height `72px` arrow), and **Minimal Arrow** (maneuver arrow + distance only).
- **OEM `DestinationMan`-Style Arrival**: Mirrors `libVMostAdapter.so` (`GI: DestinationMan`), combining a native `0x021E HUD_CIRCLE_FILLED` dot with an upward arrow for `ManeuverType = 10/12/24/25/27` (including left/right S-curves) and a `RouteState = 2 (Arrived)` fallback that hides stale lane strips and prioritizes `DestinationName`.
- **Native CJK / UTF-16BE Text Encoding**: Implements `libvmostcpp.so.1.6.0` `writeMOSTString` (`0x01` for pure ASCII, `0x00` + **UTF-16 Big-Endian** + `0x0000` for CJK/non-ASCII), displaying Chinese street and destination names natively on the OEM HUD.
- **Event-Driven Refresh & In-Process OEM State-Preserving Yield**: `hud_bridge` compares split `FNV-1a` hashes (`icon_hash`/`lane_hash`/`content_hash`) and double-buffers canvases with zero idle MOST traffic, with a 2.5-second debounce on transient no-route states. Paired with `apnl6-hud-shim.so`, `hud_bridge` goes completely hands-off (zero MOST writes) whenever OEM alerts activate while `apnl6-hud-shim.so` acts as an **in-process MHP state-preserving proxy** inside `apnl6` — mirroring and resyncing `apnnavc`-cached draw attributes (`0x0218`/`0x0219`/`0x021C`/`0x021B`), aligning `GuidingIcon` / `LaneGuidance` double-buffer visibility, replaying cached OEM icon snapshots when `apnnavc` skips redrawing identical consecutive alerts, and hiding untouched CarPlay widgets before `TopFrame` shows (eliminating both the "white outer rounded rectangle" and missing-icon bugs). Once OEM clears and the `0x0C/0x0D` (`MHP 0x0300`) hardware ACK arrives, CarPlay restores after a `250 ms` coalesce window; post-open HUD errors back off for 5 seconds.

---

## 3. Verified Vehicle & Head-Unit Platform

| Item | Verified Specification |
|---|---|
| **Vehicle** | 2021 MINI F56 JCW (F-series, factory optical windshield HUD) |
| **Head Unit** | **EntryNav2** (`xse-j6-apn-entryevo`, TI Jacinto 6 ARMv7 Cortex-A15 + NEON, hard-float) |
| **Linux Kernel** | `Linux 3.12.25-FR21.0` |
| **Firmware Build** | `202005181837` |
| **C Runtime ABI** | `eglibc 2.15` (symbol versions `GLIBC_2.4` / `GLIBC_2.7`, `arm-linux-gnueabihf`) |
| **OEM HUD Target** | Optical MOST bus `FBlock 0x82` (`HUDTerminal`), `Inst 0x00` (auto-discovered via `0xFFFF`, `Dev 0x0101` on F56) |
| **HUD Surfaces** | `TopFrame` container + `Distance` / `Unit` / `ComingStreet` text areas + `1.GuidingIcon` (`120×72`, double-buffered) + `1.LaneGuidance` (`184×17`, double-buffered) |
| **CarPlay Service** | Cinemo `/usr/local/bin/CARPLAY` (`User=carplay` UID `1081`, `WatchdogSec=75`, `/var/run/vmost_sockstream`) |
| **Native HMI Plugin** | EntryNav2 `HmiMain3D` + `/opt/hmi/data/ro/Plugins/CarPlayHudApp` (C++98 `bmw::PluginApp`, zero background polling) |
| **Persistence Note** | `/var/local` (`/dev/mmcblk0p2`) is mounted `noexec,nosuid,nodev` (ideal for `/var/local/data/CarPlayHudApp/hud.conf`, cannot execute binaries); persistent binaries must use a dedicated directory (e.g., `/opt/hud-port/`) and `/etc/systemd/system/` |

---

## 4. Architecture & Data Flow

```text
┌───────────────────┐     iAP2 (0x1D01/0x1D02/0x5200..0x5204)     ┌──────────────────────────────┐
│   iPhone CarPlay  │ ──────────────────────────────────────────► │  /usr/local/bin/CARPLAY      │
│ (Apple/Amap/etc.) │ ◄────────────────────────────────────────── │  + LD_PRELOAD carplay-shim.so│
└───────────────────┘   0x1D01 +0x001E & 0x5200 StartRGD          └──────────────┬───────────────┘
                                                                                 │
                                           trylock ring + non-blocking FSM       │ SOCK_DGRAM (non-blocking)
                                           /tmp/carplay_rgd.sock (chmod 0666)    ▼
┌───────────────────┐     MOST 0x82/0x00 + MHP (0xF1/0x05)        ┌──────────────────────────────┐
│  OEM Optical HUD  │ ◄────────────────────────────────────────── │  hud_bridge + hud_render.c   │
│ (FBlock 0x82/00)  │   /var/run/vmost_sockstream (libvmostclient)│  (State machine + vector/arc)│
└───────────────────┘                                             └────▲──────────────────▲──────┘
                                                                       │                  │
              (Optional, Asia nav cars)     /tmp/hud_oem_obs.sock ─────┘                  │ /tmp/hud_ctl.sock (non-blocking)
              ┌───────────────────────────────┐                                           │ + /var/local/data/.../hud.conf
              │  /opt/navi/asia_navi/apnl6    │                    ┌──────────────────────┴──────────────┐
              │  + LD_PRELOAD apnl6-hud-shim  │                    │  HmiMain3D + CarPlayHudApp (opt.)   │
              └───────────────────────────────┘                    │  (Native center-screen PluginApp)   │
                                                                   └─────────────────────────────────────┘
```

### Why the three-way split (`carplay-shim.so` + `hud_bridge` + `CarPlayHudApp`)?
- **Isolating `CARPLAY`**: `/usr/local/bin/CARPLAY` runs as unprivileged `User=carplay` (UID `1081`) under `WatchdogSec=75`. `carplay-shim.so` only copies packets into a `pthread_mutex_trylock` ring buffer and forwards them asynchronously over non-blocking Unix datagrams, so a stopped or restarting bridge never stalls CarPlay.
- **Isolating `HmiMain3D`**: The native settings app `CarPlayHudApp` runs inside the head unit's main UI process `HmiMain3D`. It **never touches the MOST bus and never runs background polling**: user edits are atomically saved to `/var/local/data/CarPlayHudApp/hud.conf` (debounced) and pushed over a `<= 30 ms` non-blocking `/tmp/hud_ctl.sock` request. Even when `hud_bridge` is offline, settings can still be edited and saved safely.

---

## 5. Repository Layout & Module Details

```text
hud-port/
├── build.sh                          # Zig cross-build + all 6 host test suites + ABI check + PluginApp tar
├── docs/                             # Real-vehicle HUD & settings app photos + vector render showcase
├── include/
│   ├── iap2_rgd.h                    # iAP2 0x1D01 / 0x5200..0x5204 TLV constants & BE helpers
│   ├── vmost_api.h                   # EntryNav2 libvmostclient.so.1 structs & 0x82 HUDTerminal IDs
│   ├── hud_config.h                  # Shared runtime config, car-calibrated palette rules & hud.conf I/O
│   ├── hud_render.h                  # RgdState state machine, polygon & text frame definitions
│   ├── hud_oem_obs.h                 # apnl6-hud-shim.so -> hud_bridge OEM Frame preemption protocol
│   └── obd_proto.h                   # Read-only dual-channel OBD protocol header (HSFZ + MOST 0x06/0xF0)
├── src/
│   ├── carplay_shim.c                # Non-blocking LD_PRELOAD iAP2 hook for CARPLAY (COM refcounted)
│   ├── apnl6_shim.c                  # Event-driven Asia-nav apnl6 state-preserving proxy & observer
│   ├── hud_bridge.c                  # Main MOST/MHP daemon, OEM yield, live ctl server & --ctl CLI
│   ├── hud_render.c                  # iAP2 state machine, 3 layouts, hardware arcs/polygons & UTF-16BE
│   ├── hud_probe.c                   # Read-only MOST 0x82/0x00 probe, 8s draw test, 0x0C01 & --stream-logs
│   ├── rgd_listen.c                  # Live /tmp/carplay_rgd.sock iAP2 decoder (--redact supported)
│   ├── obd_proto.c                   # HSFZ / MOST diagnostic codec (read-only allowlist)
│   └── obd_probe.c                   # Read-only dual-channel (HSFZ + MOST 0x06/0xF0) diagnostic probe
├── plugin-app/                       # Native EntryNav2 center-screen settings PluginApp (CarPlayHudApp)
│   ├── src/
│   │   ├── bmw_framework.hpp         # Minimal C++98 EntryNav2 AppFramework / BasicString<uint16_t> ABI
│   │   ├── hud_app_ids.hpp           # Single source of truth for state/action/model/text/coexistence IDs
│   │   ├── hud_storage.hpp           # Atomic hud.conf persistence + 3-crash app-guard + 256 KB rotated log
│   │   ├── hud_ctl_client.hpp        # Non-blocking AF_UNIX /tmp/hud_ctl.sock client (<= 30 ms)
│   │   └── carplay_hud_app.cpp       # 5-screen native RHMI settings app, dirty-diff cache & focus refresh
│   ├── res/
│   │   └── make_icon.py              # Pure Python stdlib 6x-supersampled 63x54 monochrome pop-up HUD icon
│   ├── toolchain/
│   │   ├── hud_app_resources.py      # Builds CarPlayHudApp.manifest / .xml / _ALL_Texts.zip / _ALL_Images.zip
│   │   └── hud_app_arm.py            # Zig ARMv7 build + offline dynamic ABI verifier + CarPlayHudApp.tar
│   ├── package/
│   │   ├── install.sh                # On-unit PluginApp installer (linker pre-check, sync & ro remount)
│   │   └── uninstall.sh              # On-unit PluginApp uninstaller (--purge removes hud.conf)
│   └── tests/
│       ├── test_hud_app_host.cpp     # Host C++98 unit tests (state machine, migration, guard, UTF-16)
│       └── test_hud_app_resources.py # RHMI bundle, 1:1 action binding, icon & fake-root install/uninstall test
├── tests/
│   ├── test_hud_render.c             # Host unit tests for renderer, layouts, palette & iAP2 state
│   ├── test_hud_bridge.c             # Host unit tests for scheduler, ctl protocol & OEM yield (42 cases)
│   ├── test_apnl6_shim.c             # Host HUD hardware simulation tests for apnl6 state proxy (10 cases)
│   ├── test_obd_probe.c              # Host unit tests for OBD read-only allowlist & protocol codec
│   └── check_diagnostic_assets.py    # Build-time ELF verifier (blocks file-log APIs & spy hooks in core)
├── deploy/                           # One-click deployment scripts (try-ram.sh / install.sh / uninstall.sh)
└── systemd/
    ├── hud-bridge.service            # Standalone systemd unit for RAM-only (/tmp) testing (multi-user.target)
    ├── hud-bridge-persist.service    # Persistent systemd unit (/opt/hud-port, multi-user.target)
    ├── CARPLAY.service.d/
    │   ├── hud-shim.conf             # RAM-only (/run) CARPLAY drop-in template
    │   └── hud-shim-persist.conf     # Persistent (/etc) drop-in with 3-crash auto-fallback
    └── apnl6.service.d/
        ├── hud-oem-obs.conf          # RAM-only (/run) optional apnl6 OEM alert observer drop-in
        └── hud-oem-obs-persist.conf  # Persistent (/etc) apnl6 observer drop-in with 3-crash auto-fallback
```

### Module Breakdown

#### 1. [`src/carplay_shim.c`](src/carplay_shim.c) → `carplay-shim.so`
Injected via `LD_PRELOAD` into `/usr/local/bin/CARPLAY` (verifies `/proc/self/exe` in `pthread_once` init and all exported hooks so it activates strictly inside `CARPLAY`):
- **Hooked Symbols** (verified on EntryNav2 `202005181837` `libNmeSDK.so` / `libNmeBaseClasses.so`):
  - `CinemoCreateIAP`: captures `ICinemoIAP*` and holds a proper COM reference via native `ICinemoIAP_AddRef` / `ICinemoIAP_Release` under a mutex (releasing the previous reference on reconnect), eliminating use-after-free crashes if CarPlay disconnects/reconnects mid-timer.
  - `NmeIAP2Message::Encode(NmeArray<uint8_t>&)`: intercepts `0x1D01` (`IdentificationInformation`) and injects `0x0006` (`0x5200/0x5203`), `0x0007` (`0x5201/0x5202/0x5204`), and `0x001E RouteGuidanceDisplayComponent` (reusing existing `ComponentID` if present or assigning a unique ID with `MaxLaneGuidanceStorageCapacity = 8`).
  - `NmeIAP2Message::Decode(const uint8_t*, int)`: captures `0x1D02`, `0x1D03`, and all `0x52xx` messages; drives `ICinemoIAP_StartRouteGuidanceUpdates` from a non-blocking `CLOCK_MONOTONIC` state machine upon `0x1D02` and forwards raw packets via a **32-slot × 4096B `pthread_mutex_trylock` ring buffer** to `/tmp/carplay_rgd.sock`.

#### 2. [`src/hud_render.c`](src/hud_render.c), [`include/hud_render.h`](include/hud_render.h) & [`include/hud_config.h`](include/hud_config.h)
Pure-C state machine and vector renderer driven dynamically by `HudConfig` (loaded from `/var/local/data/CarPlayHudApp/hud.conf` or updated live over `/tmp/hud_ctl.sock`):
- **State Machine & Debounce**: Active on `route_state` `1/2/5/6` and `3/4` when maneuvers exist; `2500ms` reroute debounce (`REROUTE_DEBOUNCE_MS`); `0x5203` clears immediately; filters `0xFFFFFFFF` sentinel distances and formats metric/imperial units.
- **Vector Polygons & Native `0x021E` Arcs (`HUD_MAX_POLY_PTS = 64`)**: Supports continuous-angle turns with dimmed junction branches, left/right U-turns, `DrivingSide`-aware roundabouts, dual-arc S-curves for highway lane changes, and OEM `DestinationMan`-style solid arrival markers; defaults to native smooth `0x021E` hardware arcs (`arc_poly_compat = 0`), car-verified across all selectable primary colors.
- **Car-Calibrated Optical Palette (`hud_config.h`)**: Validated slot-by-slot against MINI F56 hardware and `apnnavc`; rejects invisible cutout slots `0x09`/`0x0A`, exposing high-contrast primary choices (`Pure White 0x04` / `Classic Orange 0x0B` / `OEM Green 0x02`) and secondary/dim choices (`Grey 0x03` / `OEM Green 0x02` / `Hide 0x00`).
- **Three Display Layouts**:
  - `HUD_LAYOUT_COMPOSITE` (default): enlarges `0x5204` lanes ~1.6× into the top `27px` band of `1.GuidingIcon` (`120×72`), scaling the maneuver arrow into the bottom `45px`;
  - `HUD_LAYOUT_SPLIT`: routes lanes to the dedicated `1.LaneGuidance` (`184×17`) strip with a full `72px` maneuver arrow below;
  - `HUD_LAYOUT_MINIMAL`: hides lanes and displays a full `72px` maneuver arrow + distance.
- **MOST String Encoding & Sanitization**: `sanitize_street_text()` strips non-BMP emoji, collapses newlines, and caps strings at 24 characters; `hud_encode_most_string()` outputs `0x01` for pure ASCII and `0x00` + **UTF-16 Big-Endian** + `0x0000` for CJK/non-ASCII.

#### 3. [`src/hud_bridge.c`](src/hud_bridge.c) → `hud_bridge`
- Connects to `/var/run/vmost_sockstream` (`poll()`-driven) while listening on `/tmp/carplay_rgd.sock` (CarPlay RGD), `/tmp/hud_oem_obs.sock` (`apnl6` OEM alerts), `/tmp/hud_ctl.sock` (live settings & CLI control), and `/tmp/hud_log.sock` (64 KB stream-only ring buffer; core daemon performs zero on-disk log writes).
- Loads `/var/local/data/CarPlayHudApp/hud.conf` read-only via POSIX `open(O_RDONLY)` on startup (also accepts `--config /path/to/hud.conf`, `--dev 0x0101`, `--ascii`, `--test-lanes [street_text]`) and applies live control commands immediately (e.g., triggering a 5-second full-feature windshield preview on demand, or releasing the MOST HUD session immediately when disabled).
- Includes a built-in **`hud_bridge --ctl <CMD>`** POSIX `AF_UNIX` client (works cleanly on EntryNav2's minimal BusyBox without `nc -U`) supporting all 6 live commands:
  - `GET_STATUS` (bridge version, HUD session state, OEM yield, `0x0C01`, `rx5201/5202/5204` counters, and full active config)
  - `SET key=val ...` (e.g. `"SET primary_color=11 layout_mode=1"`)
  - `PREVIEW [1..15]` (default 5 s windshield preview) and `PREVIEW_STOP`
  - `RESET_HUD` (reset MOST HUD session) and `RESET_DEFAULTS` (restore default config)
- Uses split `FNV-1a` hash diff rendering and hands-off shared-`TopFrame` yielding (`2500 ms` prelude quiet window, with `250 ms` coalesced full-frame restore after `MHP 0x0300` / `0x0C/0x0D` hardware ACKs).

#### 4. [`src/apnl6_shim.c`](src/apnl6_shim.c) → `apnl6-hud-shim.so` (Optional, Asia-Nav State-Preserving Proxy & Observer)
Pure event-driven `LD_PRELOAD` proxy (spawns no threads, writes no files, zero heap allocation, `< 512 B` stack footprint; activates only inside `/opt/navi/asia_navi/apnl6`):
- Automatically learns exact `InstanceID`s for shared `TopFrame` (plus `ComingStreet`/`Distance`/`Unit`/`1/2.GuidingIcon`/`1/2.LaneGuidance`) and secondary OEM frames (`TopFrame2`, `TopFrame3`) from `0x0200`/`0x0201` + `ResultAck` replies (zero hardcoding);
- **In-Process MHP State Guard**: Addresses the `apnnavc` RAM attribute-cache (`0x0218`/`0x0219`/`0x021C`/`0x021B`), double-buffer flip, and identical-icon skip root causes inside `apnl6`'s own `vmostMostMsgSend()` packetizer buffer (`reserved_14 = 2`, zero extra flushes, zero extra `0x0D` ACKs, zero cross-process races) — resyncing skipped draw attributes before the first draw primitive, enforcing `GuidingIcon` & `LaneGuidance` double-buffer visibility on `0x020E`, replaying self-contained cached OEM icon snapshots (bounded by `MAX_SNAP_TOTAL_BYTES = 2048`) when `apnnavc` skips redrawing, hiding untouched CarPlay widgets, and forcing OEM-written text widgets visible before `TopFrame` displays;
- Emits non-blocking datagrams to `/tmp/hud_oem_obs.sock` for top-level Frame toggles, child widget touches, and `vmostd` `0x0C/0x0D` (`MHP 0x0300`) hardware ACKs; cars without factory navigation do not need this library.

#### 5. [`plugin-app/`](plugin-app/) → `CarPlayHudApp` (Native Center-Screen Settings PluginApp, Optional)
A native C++98 EntryNav2 `bmw::PluginApp` running inside `HmiMain3D` so drivers can configure the HUD directly from the MINI circular display without SSH or a phone:
- **Safety & Architecture**:
  - **100% Native MINI RHMI Controls**: Matches stock lists, checkboxes, dividers, and button navigation feel;
  - **Zero MOST I/O & Zero Background Polling**: Never links `libvmost*` and stops all timers once off-screen (`nextTimerDelayMs() == 0`). Refreshes on screen focus or user actions via `<= 30 ms` non-blocking `/tmp/hud_ctl.sock` (`2 s` refresh only while staying on the Status page, `1 s` during active 5 s preview countdown, `500 ms` debounced atomic `hud.conf` save), with a dirty-diff cache to skip redundant Etch RPCs;
  - **Native UTF-16 CJK Status Rows**: Because EntryNav2's `PluginApp::updateModel(id, const char*)` interprets narrow strings as Latin-1, dynamic CJK status rows (`HUD：v0.15.8 · 已持久安装`, `CarPlay：已收到 N 条`) use the factory UTF-16 `bmw::BasicString<unsigned short>` overload (`_ZN3bmw9PluginApp11updateModelEjRKNS_11BasicStringItEE`);
  - **Crash Guard, Config Auto-Migration & Multi-Plugin Coexistence**: Built-in `app-guard` (3 HMI starts without 120 s uptime auto-disables the plugin) and `/var/local/data/CarPlayHudApp/app.disable` kill-switch; lifecycle log rotates at `256 KB` under `/var/local/data/CarPlayHudApp/carplay-hud-app.log`; auto-migrates deprecated legacy `hud.conf` entries (`primary_color=5/6`, `arc_poly_compat=1`, `force_ascii=1`); dedicated non-overlapping IDs (`connector=213`, `focus=32754`, `weight=215`, `image=57001`) coexist cleanly alongside `EntryAad` (`210`) and `JCW Gauge` (`211`).
- **5 Screens & Features**:
  1. **Menu Entry & Home (`CarPlay HUD`)**: Appears under *MINI Connected Apps → Smartphone Apps* with a pure-stdlib `63×54` monochrome MINI F56 pop-up HUD icon; offers the **master projection toggle**, 4 submenu entries, and live bridge status.
  2. **Display Content**: Individual checkboxes for **Multi-Lane Guidance**, **Road Name**, **Distance & Units**, and **OEM Alert / Nav Yield**, plus an in-page **5-Second Windshield Preview**.
  3. **Display Colors**: Car-calibrated optical presets cycling **Primary Arrow (`Pure White` / `Classic Orange` / `OEM Green`)** and **Side Road / Dim Lane (`Grey` / `OEM Green` / `Hide`)**, with an in-page **5-Second Windshield Preview**.
  4. **Display Layout**: Radio-style selection among **Composite (Top Lanes + Bottom Arrow)**, **OEM Split (Dedicated Lane Strip + Full-Height Arrow)**, and **Minimal Arrow (Turn Arrow + Distance Only)**, with an in-page **5-Second Windshield Preview**.
  5. **Status & Maintenance**: Live bridge state, OEM yield state, HUD version + persistent/RAM mode, and live CarPlay packet counter, plus **Refresh Status**, **Reset HUD Session**, and **Restore Defaults**.

#### 6. Diagnostic & Control Utilities ([`hud_probe`](src/hud_probe.c), [`rgd_listen`](src/rgd_listen.c), [`obd_probe`](src/obd_probe.c))
- `hud_probe`: inspects MOST own address, `MPR`, auto-discovers `0x82/0x00` (`--status` / `--probe-read` / `--test-draw`, including read-only `0x0C01 CHUDSelection`), and streams live logs via `--stream-logs`.
- `rgd_listen`: standalone decoder for `/tmp/carplay_rgd.sock` (`--redact` hides street/destination names; do not run concurrently with `hud_bridge`).
- `obd_probe`: strictly read-only dual-channel diagnostic probe (HSFZ + MOST `0x06/0xF0` diagnosis tunnel; whitelists only UDS `0x01`/`0x22`/`0x19 01|02`, never sends DTC-clear/write/session commands, and never calls `vmostDebugFilterOpen()`).

---

## 6. Cross-Compilation

### Prerequisites
1. Install [Zig](https://ziglang.org/) (tested with `zig 0.17.1`) and Python 3 (stdlib only; zero third-party Python packages required).
2. Pull the two proprietary runtime libraries from your head unit's `/usr/local/lib/` (**kept local for cross-linking only; do not commit to public repos**):
   - `libvmostclient.so.1.6.0`
   - `libvmost.so.1.6.0`
3. *(Optional — required only to build `CarPlayHudApp.tar`)* Prepare a local `runtime.tar` extracted from your head unit (containing `/opt/hmi/lib/libAppFramework.A.so`, `libCoreFramework.A.so`, and `/lib/` base libraries) plus `llvm-readelf` and `llvm-ifs` for offline symbol/ABI verification (**never commit `runtime.tar` to public repos**).

### Build & Test

```bash
export RUNTIME_LIB=/path/to/entrynav2/usr/local/lib
# Optional: also build & offline ABI-verify CarPlayHudApp.tar
export RUNTIME_TAR=/path/to/entrynav2/runtime.tar
./build.sh
```

`build.sh` runs:
1. All 6 host unit test suites (`-Wall -Wextra -Werror`): `tests/test_hud_render.c`, `tests/test_hud_bridge.c` (42 cases), `tests/test_apnl6_shim.c` (10 cases), `tests/test_obd_probe.c`, `plugin-app/tests/test_hud_app_host.cpp` (C++98), and `plugin-app/tests/test_hud_app_resources.py`;
2. ARMv7 cross-compilation via `zig cc -target arm-linux-gnueabihf.2.15 -mcpu=cortex_a15+neon` for `hud_probe`, `carplay-shim.so`, `apnl6-hud-shim.so`, `rgd_listen`, `hud_bridge`, and `obd_probe`;
3. `tests/check_diagnostic_assets.py` (enforces zero file-logging imports and stream-only logging on core binaries) plus ELF machine/flag and `GLIBC_2.4`/`2.7` symbol verification;
4. If `RUNTIME_TAR` is present, builds `libCarPlayHudApp.so` and RHMI resources via `plugin-app/toolchain/hud_app_arm.py`, runs offline dynamic symbol/ABI verification, and packages `build/CarPlayHudApp.tar`.

---

## 7. Head-Unit Deployment (Prebuilt Release / Manual Setup)

> **Safety Rule**: **Never power off the ignition while `/` is mounted read-write (`rw`).** Always validate the core bridge with the RAM-only trial first before installing persistently.
>
> **Upgrade Note (from `v0.14.x` / `v0.15.3` / `v0.15.5`)**: Upgrade the core bridge archive to **`v0.15.8`** (updates both `apnl6-hud-shim.so` and `hud_bridge` — ensure `apnl6` and `hud_bridge` restart). Users already on `v0.15.5` `CarPlayHudApp` do not need to reinstall the PluginApp; users upgrading from `v0.14.x` / `v0.15.3` should upgrade `CarPlayHudApp` as well.

### 1. Core Bridge: Prebuilt Release Package (Recommended for End Users)

End users on a matching head unit can download **`mini-carplay-hud-v0.15.8-entrynav2-armhf.tar.gz`** directly from **[GitHub Releases (Latest)](https://github.com/cerary/mini-entrynav2-carplay-hud/releases/latest)** (contains the 4 stripped ARMv7 core binaries, systemd unit templates, and `try-ram.sh` / `install.sh` / `uninstall.sh` scripts; zero proprietary OEM libraries).

> **⚠️ Firmware Compatibility Note**: Prebuilt archives are compiled and car-verified on a **2021 MINI F56 JCW (EntryNav2 / firmware `202005181837` / optical MOST HUD `0x82/0x00`)**. **If your head unit firmware, hardware variant, or regional navigation version differs, always test with `sh try-ram.sh` first or compile against your own head unit's `/usr/local/lib/` (Section 6).** Both scripts run an on-unit dynamic linker pre-check and abort cleanly before touching `/` if libraries do not match.

**Prerequisites**: ENET cable connected to the vehicle OBD port with head-unit SSH enabled (`169.254.1.0`).

```sh
# 1. Copy the downloaded core archive to /tmp on the head unit
scp mini-carplay-hud-v0.15.8-entrynav2-armhf.tar.gz root@169.254.1.0:/tmp/

# 2. SSH into the head unit and extract
ssh root@169.254.1.0
cd /tmp && tar -xzf mini-carplay-hud-v0.15.8-entrynav2-armhf.tar.gz
cd /tmp/mini-carplay-hud

# 3. [Recommended First] RAM-only trial (zero flash writes; reverts completely on reboot)
sh try-ram.sh
#    Start CarPlay navigation on your iPhone to confirm HUD rendering and OEM alert yielding
#    You can also query bridge status or trigger a 5-second windshield preview via CLI:
#    /tmp/hud_bridge --ctl GET_STATUS
#    /tmp/hud_bridge --ctl "PREVIEW 5"

# 4. Once verified on your car, install persistently (/opt/hud-port + guarded systemd units)
sh install.sh

# 5. Confirm '/' is back to 'ro' before rebooting
grep ' / ' /proc/mounts
reboot
```

- **Uninstall Core Bridge**: run `sh /tmp/mini-carplay-hud/uninstall.sh`, verify `/` is `ro`, then `reboot`.

### 2. Native Center-Screen Settings App (`CarPlayHudApp`, Optional)

Once the `v0.15.8` core bridge is installed and verified, download **`CarPlayHudApp-v0.15.8-entrynav2-armhf.tar`** from **[GitHub Releases (Latest)](https://github.com/cerary/mini-entrynav2-carplay-hud/releases/latest)** (or use `build/CarPlayHudApp.tar` built in Section 6):

```sh
# 1. Copy CarPlayHudApp archive to /tmp on the head unit
scp CarPlayHudApp-v0.15.8-entrynav2-armhf.tar root@169.254.1.0:/tmp/

# 2. SSH into the head unit and extract (archive already contains top-level CarPlayHudApp/)
ssh root@169.254.1.0
cd /tmp && tar -xf CarPlayHudApp-v0.15.8-entrynav2-armhf.tar

# 3. Run install.sh (checks manifest + dynamic symbols, syncs and remounts '/' ro)
cd /tmp/CarPlayHudApp && sh install.sh

# 4. Confirm '/' is back to 'ro' before rebooting to load the PluginApp
grep ' / ' /proc/mounts
reboot
```

After reboot, open **MINI Connected Apps → Smartphone Apps → CarPlay HUD** on the center display to toggle projection, content, colors, layout, and 5-second windshield previews.

- **Uninstall Settings App**: run `sh /tmp/CarPlayHudApp/uninstall.sh` (keeps `/var/local/data/CarPlayHudApp/hud.conf`; pass `--purge` to delete config too), confirm `/` is `ro`, then `reboot`.
- **No-`rw` Emergency Kill-Switch**: `touch /var/local/data/CarPlayHudApp/app.disable` and reboot disables the plugin cleanly without touching `/`; the plugin also auto-disables after 3 boot starts without 120 s uptime (`app-guard`).

---

### 3. Manual Deployment (From-Source Core Reference)

- **Option A: RAM-Only Testing (Reverts completely on reboot)**

> **⚠️ Do NOT run bare `systemctl restart CARPLAY.service`!**
> EntryNav2's stock `CARPLAY.service` sets `KillMode=none`, so `systemctl restart` leaves the existing `CARPLAY` process running and holding MOST `0x24/0x70`. The new instance immediately throws `vmostcpp::RegistrationException (VMOST_ERR_DUPLICATE)` and crashes with **`SIGABRT` (core-dump)**. Always stop the unit and wait for old `CARPLAY` PIDs to exit before starting it again.

```sh
# 1. Copy binaries to /tmp (optionally run hud_probe --probe-read / --test-draw first; omitting dev_addr auto-discovers 0x82/0x00 via 0xFFFF)
#    On Asia-nav cars, optionally upload build/apnl6-hud-shim.so and install systemd/apnl6.service.d/hud-oem-obs.conf under /run/systemd/system/apnl6.service.d/
scp build/hud_bridge build/carplay-shim.so build/hud_probe build/rgd_listen root@169.254.1.0:/tmp/

# 2. On the head unit over SSH: install RAM-only units and cleanly restart CARPLAY
chmod 0755 /tmp/hud_bridge /tmp/carplay-shim.so /tmp/hud_probe /tmp/rgd_listen
cp systemd/hud-bridge.service /run/systemd/system/hud-bridge.service
mkdir -p /run/systemd/system/CARPLAY.service.d
cp systemd/CARPLAY.service.d/hud-shim.conf /run/systemd/system/CARPLAY.service.d/hud-shim.conf
systemctl daemon-reload
systemctl start hud-bridge.service

# Stop CARPLAY cleanly before starting (avoids KillMode=none -> VMOST_ERR_DUPLICATE SIGABRT)
systemctl stop CARPLAY.service || true
for p in $(pidof CARPLAY 2>/dev/null); do kill -TERM "$p" 2>/dev/null || true; done
i=0; while [ "$i" -lt 25 ] && [ -n "$(pidof CARPLAY 2>/dev/null)" ]; do sleep 0.2 2>/dev/null || sleep 1; i=$((i + 1)); done
for p in $(pidof CARPLAY 2>/dev/null); do kill -KILL "$p" 2>/dev/null || true; done
sleep 1
systemctl start CARPLAY.service
```

- **Option B: Guarded Persistent Install**
  `/var/local` is mounted `noexec`. Place binaries under `/opt/hud-port/`, install `systemd/hud-bridge-persist.service` (`WantedBy=multi-user.target` so cars without factory navigation also auto-start cleanly) and `systemd/CARPLAY.service.d/hud-shim-persist.conf` (includes `/tmp/.hud_shim_tries` **3-crash fallback** to stock `CARPLAY`) under `/etc/systemd/system/` (Asia-nav vehicles may optionally install `apnl6-hud-shim.so` and `systemd/apnl6.service.d/hud-oem-obs-persist.conf`), then run `sync && mount -o remount,ro /` and verify `/` is `ro`.

---

## 8. Navigation App Compatibility

| App | Maneuver Icon / Distance / Road Name | Lane Guidance (`0x5204`) | Notes |
|---|---|---|---|
| **Apple Maps** | Supported | **Supported** (2–8 lanes near junctions) | Emits `0x5201`, `0x5202`, and `0x5204` |
| **Amap (高德地图)** | Supported | **Not emitted by app** | The tested iOS version drew lanes on the CarPlay screen but sent no `0x5204` updates over iAP2 |
| **Baidu Maps (百度地图)** | Supported | Supported (protocol-level `0x5204`) | Depends on app version |

---

## 9. Release History & Changelog

| Version / Commit | Key Improvements & Fixes |
|---|---|
| **`v0.15.8`** (Current Stable) | • **Root-Cause Fix for OEM Speed-Camera "White Outer Frame" & Missing Alert Icon (`apnl6-hud-shim.so` State-Preserving Proxy)**: Deep disassembly of factory `apnnavc` revealed per-instance RAM draw-attribute caching (`GudingIcon1/2_LineColor / LineWidth / FillMode / FillColor`, reset only at HUD startup, never by `0x0220`), separate double-buffer front tracking, and identical-icon skip logic. After CarPlay drew white (`0x04`) arrows or flipped shared `0x0005/0x0006`, `apnnavc`'s next orange (`0x0B`) speed-camera outer rounded rectangle hit its RAM cache and skipped `0x0218`/`0x021B` (rendering white), or skipped redrawing identical consecutive alerts altogether. `apnl6-hud-shim.so` is upgraded into a **pure event-driven, in-process MHP packetizer state-preserving proxy** (zero extra flushes, zero extra `0x0D` ACKs, zero heap allocation, `< 512 B` stack): dynamically learns all shared `TopFrame` widget `InstanceID`s, mirrors OEM's 4 draw attributes and resyncs skipped ones right before the first `0x021D/0x021E/0x021F/0x0215`, enforces `GuidingIcon` & `LaneGuidance` double-buffer visibility on `0x020E`, replays self-contained cached OEM icon snapshots (capped at `MAX_SNAP_TOTAL_BYTES = 2048`) when `apnnavc` skips redrawing, hides untouched CarPlay widgets, and force-shows OEM-written text widgets before `TopFrame` displays via `0x0204` or `0x020E` (immune to CarPlay `show_street=0`/`show_distance=0`, prelude `vis=0`, and high-priority queue reordering).<br>• **Hands-Off Shared-`TopFrame` Yield & Fast Post-Clear Restore (`hud_bridge`)**: Keeps `hud_bridge` strictly zero-TX during active shared `TopFrame` alerts with a `2500 ms` prelude quiet window, while preventing OEM post-clear child hides (`0x0204(child, 0)`) from demoting the `250 ms` HW-ACK restore into a `2500 ms` freeze.<br>• **Real-Car Verification & Expanded Tests**: Road-tested on 2021 MINI F56 JCW confirming crisp full-orange OEM speed-camera icons with zero missing graphics; added `tests/test_apnl6_shim.c` (**10** hardware-simulation cases) and expanded `tests/test_hud_bridge.c` to **42** cases, all passing under ASan/UBSan and `build.sh` zero-disk ELF verification. |
| **`v0.15.5`** | • **Fast OEM Clear Restore via `MHP 0x0300` Packetizer-Flush ACK**: Firmware disassembly of `apnnavc` confirmed F56 optical HUDs acknowledge packetized `OpType=0x08` commands (`0x0204`/`0x020E`/`0x0220`) via `func=0x0300 op=0x0D` on `vmostMostPacketizerFlush()` rather than per-function `0x0D` replies; `apnl6-hud-shim.so` now hooks `vmostMostPacketizerFlush` and `hud_bridge` tracks self `inflight_flush` counters so OEM alert clears enter the `60 ms` restore coalesce window immediately instead of waiting for the `1500 ms` fallback timeout.<br>• **Event-Driven Shared-`TopFrame` & Multi-Frame Yield Hardening**: Added multi-frame OEM occupancy tracking, active `0x0204(inst, 1)` unhide for shared widgets previously hidden by CarPlay, ~`50 ms` prep-window protection on `hud_session_close`, `HUD_OEM_EV_RESET` recovery on `apnl6` restart, `0x020E` `inst_off=0x0000` ACK matching + double-buffered `icon_front` sync, `0x0215` (`CImageAddBitmap`) child-touch & foreign `ErrorAck` filtering, live `SET oem_yield` state reconciliation, and zero redundant `0x0210` writes on disabled text widgets.<br>• **`CarPlayHudApp` Lifecycle Safety & `carplay-shim.so` Hardening**: Isolated `HmiMain3D` queued timers across `onFinalize -> onInit` with generation-tagged `RunnableRing`, added full I/O error checks in `writeFileAtomically` and process-relative 64-bit `monoSec()`, hardened `carplay-shim.so` mutex/atomic flags + `SOCK_CLOEXEC`/`MSG_NOSIGNAL` + 5-attempt `StartRouteGuidanceUpdates` retry for slow wireless iAP2 handshakes, and dropped the boot-race `/tmp/carplay_rgd.sock` hard gate in `CARPLAY.service` persistent drop-in.<br>• **Expanded Test Coverage**: Expanded `test_hud_bridge.c` to **41** regression cases plus `RunnableRing` / atomic-storage host tests, all verified clean under ASan/UBSan. |
| **`v0.15.3`** | • **Native Center-Screen Settings PluginApp (`CarPlayHudApp`)**: Added a pure-C++98 EntryNav2 `bmw::PluginApp` under `plugin-app/` accessible from *MINI Connected Apps → Smartphone Apps → CarPlay HUD*. Provides live in-car control over **master toggle, display content (lanes/road/distance/OEM yield), display colors, display layouts (Composite / OEM Split / Minimal), 5-second windshield previews**, and **runtime status / HUD reset / restore defaults** — with zero MOST I/O in `HmiMain3D`, zero background polling, dirty-diff model updates, 3-start-without-120s `app-guard` + `app.disable` kill-switch, and non-overlapping coexistence IDs alongside `JCW Gauge`.<br>• **Real-Car + `apnnavc` 11-Slot Palette Calibration & Native Smooth Arcs**: Verified all EntryNav2 MOST `0x82/0x00` palette slots on MINI F56 hardware; blocked invisible cutout slots `0x09`/`0x0A`, converged UI presets to high-contrast primary (`Pure White 0x04` / `Classic Orange 0x0B` / `OEM Green 0x02`) and secondary/dim (`Grey 0x03` / `OEM Green 0x02` / `Hide 0x00`), defaulted to native smooth `0x021E` hardware arcs (`arc_poly_compat=0`), and added automatic legacy `hud.conf` migration.<br>• **Live Config Channel, UTF-16 CJK Status & Custom Icon**: Added shared `include/hud_config.h`, atomic `/var/local/data/CarPlayHudApp/hud.conf`, non-blocking `/tmp/hud_ctl.sock` (`GET_STATUS`/`SET`/`PREVIEW`/`PREVIEW_STOP`/`RESET_HUD`/`RESET_DEFAULTS`), and `hud_bridge --ctl <CMD>` POSIX client (for BusyBox without `nc -U`); switched dynamic CJK status rows to EntryNav2's native UTF-16 `BasicString<unsigned short>` overload (`HUD：v0.15.3 · 已持久安装`, `CarPlay：已收到 N 条`); added pure-stdlib 6×-supersampled `63×54` monochrome MINI F56 pop-up HUD icon (`res/make_icon.py`).<br>• **Read-Only Dual-Channel Probe & Full Test Suite**: Added strictly read-only `obd_probe` (HSFZ + MOST `0x06/0xF0`); expanded `test_hud_bridge.c` to **19** cases and `build.sh` to run 5 host test suites plus optional `RUNTIME_TAR` offline ABI-verified `CarPlayHudApp.tar` packaging; full real-vehicle verification passed on 2021 MINI F56 JCW. |
| **`v0.14.11`** | • **Clean Shared-`TopFrame` OEM Alert Yield (Zero Overlap)**: Real-car captures confirmed Asia-region `apnl6` reuses shared `TopFrame (0x0001)` for speed-camera alerts, writing only `0x0002` text and one of `0x0005/0x0006` icon buffers; `hud_bridge` now tracks child widgets recently written by `apnl6` (2s window) and selectively hides untouched CarPlay widgets (`0x0003` distance, `0x0004` unit, `0x0009/0x000a` lanes, and the alternate double-buffered icon slot) on shared-frame `HUD_OEM_YIELD`, leaving the OEM warning pristine and restoring CarPlay cleanly afterward.<br>• **Hardware-ACK Driven Fast Restore (Replacing Fixed-Delay Timers)**: `apnl6-hud-shim.so` now invokes `g_real_send()` before emitting datagrams (eliminating the `vis=0/1` flush race), reports shared child touches (`HUD_OEM_EV_CHILD_TOUCH`), and forwards `apnl6`'s own `0x0C/0x0D/0x0F` hardware ACKs (`HUD_OEM_EV_HW_ACK`) from `shim_msg_cb`; `hud_bridge` tracks per-slot in-flight self-ACKs and restores `60 ms` after an OEM clear ACK (`200 ms` coalesce for `0x0210/0x0220` child touches so `apnl6`'s draw-to-`vis=1` gap never races, with a `1500 ms` safety fallback); street/maneuver updates self-heal `TopFrame` visibility and `CREATE_INSTANCE` wait is extended to `4500 ms` to avoid duplicate opens.<br>• **Protocol Compliance & Clean SSH Pipe Exit**: Constrained `0x021C FillMode` strictly to factory `{2, 3}`; `hud_probe --stream-logs` now watches `SIGHUP`, parent PID, and `STDOUT_FILENO` `POLLHUP\|POLLERR` to exit immediately on SSH disconnect (preventing orphaned processes from stalling EntryNav2's socket-activated `sshd@*.service` into `Result=timeout` and triggering `ResetManager` reboots); car-verified across 50+ min unplugged driving with zero reboots and zero HUD drops; `test_hud_bridge.c` expanded to **16** regression cases. |
| **`v0.13.42`** | • **Eliminate `CARPLAY` Disconnect/Reconnect Crash (`carplay-shim.so`)**: Acquire a proper COM reference on `ICinemoIAP*` via native `ICinemoIAP_AddRef` / `ICinemoIAP_Release`, eliminating use-after-free crashes when `CARPLAY` releases `ICinemoIAP` via vtable while the worker is retrying `StartRouteGuidanceUpdates`; replaced blocking `usleep` loops with a non-blocking `CLOCK_MONOTONIC` state machine so `g_ring` never stalls; parses existing `0x001E` `ComponentID` when present and guards all exported hooks with `g_is_carplay`.<br>• **Full Protocol Alignment for Non-Nav Vehicles**: Added automatic `0x82/0x00` `dev_addr` discovery via `0xFFFF`; fixed MHP open to match factory `0xF1/0x05 func=0x0000 op=0x0C` + `0xF1/0x06` listener; aligned `0x022B FRAME_ADD_ITEM` payload to `[frame_id, item_id, 0x00, role]` and `HUD_TYPE_TEXTAREA = 0x01` per factory `apnnavc`; switched `0x0204`/`0x020E`/`0x0219`/`0x021D`/`0x021E`/`0x0220` to factory `op=0x08` (`START_RESULT`), cutting redundant MOST RX ACKs by ~85%; added read-only `0x0C01 CHUDSelection` diagnostic query to `hud_probe --test-draw`.<br>• **Bridge & Observer Hardening (`hud_bridge` / `apnl6-hud-shim.so`)**: Converted `apnl6-hud-shim.so` to `pthread_once` init with bounded self-cleaning handle/instance tables and `0x0201 CGetInstance` tracking; isolated optional-widget `0x0F Error` during `g_hud_opening`, handled `vmost_fd` `POLLERR\|POLLHUP` to prevent 100% CPU spin, completed `0x020E` OEM yield/clear state transitions, reduced session open wait, eliminated initial blank-icon flash, warned on `0x0C04 0×0` size replies, and closed all sockets on `vmostConnect` failure.<br>• **Universal Boot Target & Safe Restart**: Switched `systemd/hud-bridge*.service` to `WantedBy=multi-user.target` for non-nav vehicles; documented safe `CARPLAY.service` stop/kill/start for `KillMode=none`; expanded `test_hud_bridge.c` to 10 regression cases. |
| **`v0.13.32`** | • **Exact OEM HUD Yield via `apnl6-hud-shim.so`**: Added a minimal read-only `LD_PRELOAD` observer (`src/apnl6_shim.c`, `include/hud_oem_obs.h`) for EntryNav2 Asia nav (`apnl6`) that passively taps `vmostConnect()` and `vmostMostMsgSend()`. It learns top-level OEM HUD Frame `InstanceID`s (`0x0200 CCreateInstance` with `type == 0x08 HUD_TYPE_FRAME`: `TopFrame`, `TopFrame2` speed-camera alerts, `TopFrame3` junction views) from `ResultAck`, ignoring child widget toggles, and notifies `hud_bridge` over non-blocking `/tmp/hud_oem_obs.sock` for instant yield (`vis=1`) and full-frame restore (`vis=0` / release).<br>• **Pure Event-Driven `hud_bridge` Cleanup**: Removed legacy `0x0205 CIsVisible` polling (`--poll-vis`), 12s idle forced redraws, dead keepalive timestamps, and 15s blind timeout restore. Kept OEM yield hold outside `HudSession` so CarPlay reconnects cannot drop yield state; zero idle MOST traffic on highways.<br>• **Zero On-Unit Log File Writes**: Switched all binaries to stream-only logging (fixed 64 KB in-memory ring + `/tmp/hud_log.sock`, `StandardOutput/Error=null` in `systemd` units) with compile-time verification in `tests/check_diagnostic_assets.py`.<br>• **Deployment & Tests**: Added `systemd/apnl6.service.d/` RAM & persistent drop-ins (with 3-try boot crash guard) and updated `build.sh` and `tests/test_hud_bridge.c`. |
| **`v0.13.16`** | • **Composite Lane + Arrow Layout**: Enlarged `0x5204` lane guidance (~1.6× taller) into the top `27px` band of `1.GuidingIcon` (`120×72`) aligned with the distance readout, and scaled/lowered the maneuver arrow into the bottom `45px`; expanded `HUD_MAX_POLYS` to `96`.<br>• **Text Sanitization & Nav-Source Switching**: Added `sanitize_street_text()` (strips non-BMP emoji, collapses newlines, caps at 24 chars), preserved cached names across empty delta updates, cleared stale maneuver/lane caches when switching nav apps (`Apple Maps <-> Amap`) or shortening routes, and added nearest-maneuver fallback.<br>• **Split-Hash Diff Rendering**: Separated `icon_hash`/`lane_hash` from `content_hash` so routine distance countdown ticks update only text areas without flickering or re-uploading the vector canvas.<br>• **Live Log Streaming & Bounded Shim Fallback**: Added `/tmp/hud_log.sock` (64 KB ring buffer) and `hud_probe --stream-logs` in `hud_bridge`, plus non-blocking log datagrams with a 32 KB bounded file fallback in `carplay-shim.so`.<br>• **OEM Yield Recovery & Clock-Skew Guard**: Fixed `uint64_t` underflow when `EXTERNAL CREATE` arrives during `vmostProcessMessages()`, and cleared `oem_preempted` after the 15s `[HUD_PROBE]` gentle restore when `0x0205` (`IsVisible`) receives no reply—preventing startup bursts from locking normal 1 Hz guidance into 15s updates; added `tests/test_hud_bridge.c`.<br>• *Historical open item (resolved in `v0.13.32`)*: OEM nav/speed-camera popup preemption is now handled cleanly via `apnl6-hud-shim.so` tracking top-level `TopFrame`/`TopFrame2`/`TopFrame3`. |
| **`d2d6598` / `ec7ee08`** | • Aligned `0x021E` circle/arc coordinate mapping strictly with EntryNav2's `0 = 3 o'clock, counter-clockwise` (`0.1°`) model across turns, U-turns, and roundabouts, with regression tests.<br>• Restored full bilingual architecture and module reference documentation. |
| **`4a1b063` / `dd0264b`** | • Added native `0x021E` hardware circles/arcs, roundabout base rings, `DestinationMan`-style arrival markers, and dual-arc S-curves for highway lane changes.<br>• Added `docs/hud_render_showcase.png` rasterized vector overview and real-car cockpit photos. |
| **`7e22fad` ~ `8671c7e`** | • Initial core port (`v0.13.5`): non-blocking `carplay-shim.so`, MHP/MOST `hud_bridge` with double-buffered rendering and UTF-16BE CJK support, `systemd` RAM/persistent templates, and PolyForm Noncommercial 1.0.0 license. |

---

## 10. Copyright & Noncommercial License

- **Copyright**: `Copyright (c) 2026 cerary. All rights reserved.`
- **Originality**: All pure-C / C++98 source files in this repository are **original work written from scratch** by the author based on live vehicle captures and binary analysis, with zero third-party code or static image assets; `libvmostclient.so.1`, `libvmost.so.1`, `libAppFramework.A.so`, and `libCoreFramework.A.so` belong to your own head unit and are not distributed here.
- **License**: Licensed under **[PolyForm Noncommercial License 1.0.0](LICENSE)**:
  - ✅ **Permitted**: Personal study, research, inspection, noncommercial personal vehicle use, and noncommercial forks/modifications (must retain the original copyright notice and `LICENSE`).
  - ❌ **Commercial Use Prohibited**: Commercial use, bundling, paid retrofit/coding services, or commercial hardware/software distribution is strictly prohibited.

> **If you like this project, please drop a Star ⭐ — it really helps and motivates continued work!**
