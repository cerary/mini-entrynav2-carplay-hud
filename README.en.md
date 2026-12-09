# MINI EntryNav2 CarPlay → OEM Optical MOST HUD (`mini-entrynav2-carplay-hud`)

**Language / 语言：** [简体中文](README.md) | [English](README.en.md)

> **If this project helped or inspired you, please consider giving it a Star ⭐!**
>
> **Sister Project**: Want a native concentric sport instrument cluster on the MINI F56 circular center display (26+ live CDS telemetry metrics including coolant/oil temps, G-force, torque/power, fuel/trip, 0–100 timer & steering angle — no OBD dongle)? Check out **[MINI EntryNav2 JCW Panoramic Sport Gauge (`MINI-EntryNav2-JCW-Gauge`)](https://github.com/cerary/MINI-EntryNav2-JCW-Gauge)** — co-tested long-term alongside this HUD bridge on the same vehicle.
>
> **Original Work & Noncommercial License**: All pure-C core code in this repository is 100% original work written from scratch via real-vehicle captures and protocol analysis. Permitted for personal learning, research, and noncommercial use only — **commercial use is strictly prohibited** (see [LICENSE](LICENSE)).

Real-time **iPhone CarPlay Route Guidance** (vector turn/roundabout/destination icons, exit angles & junction branches, distance/units, UTF-16BE street names, and lane guidance) rendered onto the factory windshield Head-Up Display of **MINI F-series EntryNav2** head units over MOST `FBlock 0x82 / Inst 0x00` (`HUDTerminal`).

> **🚗 Vehicle Compatibility Notice**:
> - All layout geometry, `0x021E` arc calibration, Asia-region `apnl6` OEM speed-camera/nav yield hooks, and `systemd` templates in this repository are **developed and tuned specifically on a 2021 MINI F56 JCW (EntryNav2 ARMv7 Linux 3.12.25 + optical MOST HUD)**.
> - Other BMW / MINI EntryNav2 head units (especially EU/US `EBNavigation`, non-MOST HUD variants, or different firmware revisions) may differ in service names or HUD behavior — **always verify in RAM-only `/tmp` mode first**.
>
> This repository contains only the pure-C head-unit core (`carplay-shim.so`, `apnl6-hud-shim.so`, `hud_bridge`, `hud_probe`, `rgd_listen`, renderer, unit tests, and `systemd` templates). It excludes the Android companion APK and proprietary head-unit libraries.
>
> **⚠️ Prerequisites (Read First)**:
> - Everything in this repository (extracting head-unit libraries for cross-linking, uploading binaries, injecting `carplay-shim.so`, and managing `systemd` units) **strictly assumes your EntryNav2 head unit already has `root` SSH access enabled over ENET** (alongside working CarPlay and the factory optical MOST HUD).
> - **Due to OEM copyright, security, and compliance considerations, this repository does NOT provide any methods, tools, keys, or guides for unlocking or enabling `root` SSH access on the head unit.** Without existing `root` SSH access to your head unit, you cannot deploy this project.

---

## 1. Real-Vehicle Photos & Vector Render Showcase

| Optical HUD Close-Up (CJK + Distance + Arrow) | Center CarPlay Navigation Sync | Cockpit View (HUD + Cluster + Center) |
| :---: | :---: | :---: |
| ![OEM HUD Close-Up](docs/realcar_hud_closeup.jpg) | ![CarPlay Center Screen](docs/realcar_carplay_screen.jpg) | ![Real-Car Cockpit View](docs/realcar_hud_cockpit.jpg) |

![EntryNav2 HUD Vector Render Showcase](docs/hud_render_showcase.png)

*Rasterized directly from real `0x021D` polygon and `0x021E` circle/arc draw commands emitted by `hud_render.c` — zero static bitmap assets.*

---

## 2. Architecture Principles & Advantages (Apple iAP2 + OEM EntryNav2 Stack)

The input is **Apple iAP2 Route Guidance**; the output is the **native EntryNav2 MOST HUD**. A bridge that maps every right turn to the same icon discards the exit angle. This renderer keeps that angle and can draw the other branches of the junction alongside the chosen one.

### 1. Reading Apple iAP2 Route Guidance directly
- **Compliant Identification & Native Subscription**: `NmeIAP2Message::Encode` patches `0x1D01` (`IdentificationInformation`) with `0x001E RouteGuidanceDisplayComponent` (`0x0000..0x0008` in exact iAP2 order) plus `0x0006` (`0x5200/0x5203`) and `0x0007` (`0x5201/0x5202/0x5204`), then triggers native `ICinemoIAP_StartRouteGuidanceUpdates` upon `0x1D02 IdentificationAccepted` (verified against `libNmeSDK.so`, `libNmeBaseClasses.so`, and `libNmeVfs.so`).
- **Junction and lane geometry**: `0x5201` carries route state, road and destination names, and distance; `0x5202` carries `ManeuverType`, `ExitAngle` (−180° to +180°), `JunctionType`, `JunctionElementAngles[]` and `DrivingSide`; `0x5204` carries each lane’s position, status, directions and highlighted direction. The renderer uses the fields the map app sends; it does not infer missing lanes from video.

### 2. Native Optical MOST HUD Vector Rendering (Verified Against OEM Libraries)
Verified against factory `libVMostAdapter.so`, `libvmostclient.so.1.6.0`, and `libvmostcpp.so.1.6.0`, `hud_render.c` emits native `HUDTerminal` (`FBlock 0x82 / Inst 0x00`, `MHP 0xF1/0x05`) drawing primitives with zero bitmap assets:
- **Continuous-Angle Turns & Junction Context**: Smooth circular-fillet turns rotated by exact `ExitAngle`, paired with `Open V-Chevron` arrowheads and dimmed (`HUD_COLOR_DIM = 3`) `JunctionElementAngles[]` non-navigated branches.
- **Hardware `0x021E` Arcs & Seamless `0x021D` Polygons**: Aligns strictly with EntryNav2's verified `0x021E` coordinates (`0 = 3 o'clock counter-clockwise`, `0.1°` units) for turn fillets, roundabout base rings (`HUD_CIRCLE_FULL`) and active arcs, U-turn arches, tangent-matched **S-curves** (`HUD_CIRCLE_ARC`) on highway lane changes / offset arrivals, and solid arrival markers (`HUD_CIRCLE_FILLED`), paired with `0x021D` polygons (38–58 vertices verified cleanly on hardware).
- **Lane guidance**: `0x5204` supplies each lane’s position, status and branch angles, composited into the top `27px` band of `1.GuidingIcon`. White marks usable or preferred directions; grey preserves the alternatives. The strip is not cropped from the CarPlay video.
- **OEM `DestinationMan`-Style Arrival**: Mirrors `libVMostAdapter.so` (`GI: DestinationMan`), combining a native `0x021E HUD_CIRCLE_FILLED` dot with an upward arrow for `ManeuverType = 10/12/24/25/27` (including left/right S-curves) and a `RouteState = 2 (Arrived)` fallback that hides stale lane strips and prioritizes `DestinationName`.
- **Native CJK / UTF-16BE Text Encoding**: Implements `libvmostcpp.so.1.6.0` `writeMOSTString` (`0x01` for pure ASCII, `0x00` + **UTF-16 Big-Endian** + `0x0000` for CJK/non-ASCII), displaying Chinese street and destination names natively on the OEM HUD.
- **Event-driven refresh & HW-ACK OEM preemption**: `hud_bridge` compares split `FNV-1a` hashes (`icon_hash`/`lane_hash`/`content_hash`) and double-buffers canvases with zero idle MOST keepalive traffic. A transient no-route state has a 2.5-second debounce; optional `apnl6-hud-shim.so` drives **hardware-ACK OEM preemption and clean shared-frame yielding** (selectively hiding stale CarPlay distance/unit/lane widgets and the unused double-buffered icon slot when OEM alerts reuse `TopFrame`, then restoring the full frame within `60 ms` of the `0x0C/0x0D` hardware ACK once OEM clears); post-open HUD errors back off for 5 seconds.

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
| **Persistence Note** | `/var/local` (`/dev/mmcblk0p2`) is mounted `noexec,nosuid,nodev` and cannot execute binaries; persistent installs must use a dedicated directory (e.g., `/opt/hud-port/`) and `/etc/systemd/system/` |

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
└───────────────────┘                                             └──────────────▲───────────────┘
                                                                                 │ /tmp/hud_oem_obs.sock
                                           (Optional, Asia nav cars only)        │ TopFrame/TopFrame2 vis
                                                                  ┌──────────────┴───────────────┐
                                                                  │  /opt/navi/asia_navi/apnl6   │
                                                                  │  + LD_PRELOAD apnl6-hud-shim │
                                                                  └──────────────────────────────┘
```

### Why the two-process split (`carplay-shim.so` + `hud_bridge`)?
- `/usr/local/bin/CARPLAY` runs as unprivileged `User=carplay` (UID `1081`) under `WatchdogSec=75`. Blocking the Cinemo iAP2 RX thread or calling MOST directly from inside `CARPLAY` risks triggering watchdog resets.
- `carplay-shim.so` handles component advertisement, subscription and packet copying. The receive thread uses `pthread_mutex_trylock`: a busy lock or full queue drops that copy rather than waiting for the HUD. A worker forwards copies via non-blocking Unix datagrams, so a stopped or restarting bridge does not make the head unit’s CarPlay receive callback wait for MOST.

---

## 5. Repository Layout & Module Details

```text
hud-port/
├── build.sh                          # Zig cross-compilation + host unit tests + asset & ELF ABI check
├── docs/                             # Real-vehicle photos and vector render showcase
├── include/
│   ├── iap2_rgd.h                    # iAP2 0x1D01 / 0x5200..0x5204 TLV constants & BE helpers
│   ├── vmost_api.h                   # EntryNav2 libvmostclient.so.1 structs & 0x82 HUDTerminal IDs
│   ├── hud_render.h                  # RgdState state machine, polygon & text frame definitions
│   └── hud_oem_obs.h                 # apnl6-hud-shim.so -> hud_bridge OEM Frame preemption protocol
├── src/
│   ├── carplay_shim.c                # Non-blocking LD_PRELOAD iAP2 hook for CARPLAY (COM refcounted)
│   ├── apnl6_shim.c                  # Read-only Asia-nav apnl6 observer (TopFrame/TopFrame2 alerts)
│   ├── hud_bridge.c                  # Main MOST/MHP session daemon, OEM yield & diff renderer
│   ├── hud_render.c                  # iAP2 state machine, hardware arcs, polygons and UTF-16BE text
│   ├── hud_probe.c                   # Read-only MOST 0x82/0x00 probe, 8s draw test, 0x0C01 & --stream-logs
│   └── rgd_listen.c                  # Live /tmp/carplay_rgd.sock iAP2 decoder (--redact supported)
├── tests/
│   ├── test_hud_render.c             # Host-side unit tests for renderer & iAP2 state (-Wall -Wextra -Werror)
│   ├── test_hud_bridge.c             # Host-side scheduler/protocol/preemption unit tests (16 cases)
│   └── check_diagnostic_assets.py    # Build-time ELF verifier (blocks file-log APIs & spy hooks)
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
  - `NmeIAP2Message::Encode(NmeArray<uint8_t>&)`: intercepts `0x1D01` (`IdentificationInformation`) and injects:
    - `0x0006 MessagesSentByAccessory`: `0x5200` (`StartRouteGuidanceUpdates`), `0x5203` (`StopRouteGuidanceUpdates`);
    - `0x0007 MessagesReceivedFromDevice`: `0x5201`, `0x5202`, `0x5204`;
    - `0x001E RouteGuidanceDisplayComponent` (parses the existing `ComponentID` if `0x001E` is already present, or assigns a unique `ComponentID` and advertises road/maneuver capacities plus `MaxLaneGuidanceStorageCapacity = 8`).
  - `NmeIAP2Message::Decode(const uint8_t*, int)`: captures `0x1D02`, `0x1D03`, and all `0x52xx` messages:
    - Upon `0x1D02 IdentificationAccepted`, drives `ICinemoIAP_StartRouteGuidanceUpdates(iap, 1, &comp_id)` from a non-blocking `CLOCK_MONOTONIC` state machine (up to 3 retries + one 2.5s refresh if no `0x52xx` arrives) without ever stalling ring-buffer draining.
    - Copies raw iAP2 packets into a **32-slot × 4096B `pthread_mutex_trylock` ring buffer**, drained by a background thread over `/tmp/carplay_rgd.sock` so the RX thread never blocks.

#### 2. [`src/hud_render.c`](src/hud_render.c) & [`include/hud_render.h`](include/hud_render.h)
A pure-C state machine generates maneuver and lane graphics from navigation data. The frame consists of polygons, arcs and text; there are no bitmap icons.
- **State Machine & Debounce**:
  - Active on `route_state` `1/2/5/6` and `3/4` when maneuvers exist;
  - `2500ms` reroute debounce (`REROUTE_DEBOUNCE_MS`) prevents flickering or premature maneuver cache wipes during brief `route_state=0` transitions; `0x5203` clears immediately;
  - Filters out `0xFFFFFFFF` sentinel distance values and formats both metric (`m`/`km`) and imperial (`ft`/`yd`/`mi`) units.
- **Vector polygons and native `0x021E` arcs (`HUD_MAX_POLY_PTS = 64`)**:
  - Verified against factory `libVMostAdapter.so` (`0x021D ImageAddPolygon` accepts a `uint8_t` point count up to 255, and `0x021E ImageAddCircle` draws hardware circles/arcs); EntryNav2 renders 38–58 vertex solid polygons cleanly with zero `[HUD_ERR]`.
  - **Turns**: a constant-radius hardware arc joins the entry and exit segments. The radius and tangent points adapt to the exit angle; `JunctionElementAngles[]` supplies the dim side roads.
  - **U-turns**: two straight stems meet a 180° `0x021E` upper arc. Left and right U-turns mirror the stems; the arc runs across the top from 3 to 9 o’clock in both cases.
  - **Roundabouts**: the grey full ring and unused exits are drawn first, then the white entry stem, selected arc, exit stem and open chevron. `ExitAngle` selects the exit; `DrivingSide` selects which way around the ring to draw.
  - **Highway Lane Changes (`52/53`) & Destination Arrival (`10/12/24/25/27` / `route_state=2`)**: dual-arc `0x021E HUD_CIRCLE_ARC` S-curves for smooth lateral transitions, paired with OEM `GI: DestinationMan` styling (`0x021E HUD_CIRCLE_FILLED` dot + upward arrow).
- **Lane guidance (composited in top `27px` of `1.GuidingIcon`)**:
  - Parses `0x5204` lanes (`position`, `status` 0/1/2, multiple `angles[]`, `highlighted_angle`) with fallback rendering if `0x0012 lane_guidance_showing` is omitted.
  - When lane guidance is active, enlarges the lane strip (~1.6× taller) into the top `27px` band of `1.GuidingIcon` (`120×72`) aligned horizontally with the distance readout, and scales/lowers the maneuver arrow into the bottom `45px` band; fits up to 5 lanes directly in the `120px` width or a 4-lane window around usable/preferred lanes with `0x021E` ellipsis dots.
- **MOST String Encoding & Sanitization**:
  - `sanitize_street_text()` strips non-BMP emoji, collapses newlines/control chars, and caps strings at 24 characters; ignores empty road/destination delta packets and clears stale maneuver/lane caches when switching nav apps (`Apple Maps <-> Amap`) or starting a shorter route.
  - `hud_encode_most_string()`: `0x01` + 8-bit bytes + `0x00` for pure ASCII; `0x00` + **UTF-16 Big-Endian** + `0x0000` for CJK / non-ASCII (verified against `libvmostcpp.so.1.6.0` `writeMOSTString`).

#### 3. [`src/hud_bridge.c`](src/hud_bridge.c) → `hud_bridge`
- Connects to `/var/run/vmost_sockstream` via `vmostConnect(..., use_glib_mainloop=0)` (`poll()`-driven) and binds `/tmp/carplay_rgd.sock` (`chmod 0666` for UID `1081`), plus `/tmp/hud_log.sock` and `/tmp/hud_log_ingest.sock` (64 KB ring buffer) for live log streaming via `hud_probe --stream-logs`.
- Opens an MHP session (`0xF1/0x05`, `func=0x0000`, `op=0x0C`), creates and binds via factory `0x022B` format `TopFrame` (`0x08`), `Distance`/`Unit`/`ComingStreet` (`0x01`), `1.GuidingIcon`/`2.GuidingIcon` (`0x04`), and `1.LaneGuidance`/`2.LaneGuidance` (`0x04`) on `0x82/0x00`, using factory `apnnavc` `op=0x08` (`START_RESULT`) for draw and visibility commands (`0x0204`/`0x020E`/`0x0219`/`0x021B`/`0x021C`/`0x021D`/`0x021E`/`0x0220`).
- **Split-Hash Diff Rendering**: Splits `icon_hash` and `lane_hash` from `content_hash` so routine distance countdown ticks update only `Distance`/`Unit` text without re-uploading or flickering the `1.GuidingIcon` vector canvas.
- **Event-Driven Rendering & HW-ACK OEM Preemption**:
  - Pairs with `apnl6-hud-shim.so` over `/tmp/hud_oem_obs.sock` to observe factory `apnl6` top-level `TopFrame`/`TopFrame2` (speed-camera alerts)/`TopFrame3` visibility, child widget touches, and `vmostd` hardware ACKs: when an OEM alert reuses shared `TopFrame`, selectively hides stale CarPlay distance/unit/lane widgets and the unused icon buffer (leaving OEM text and active icon untouched), then restores the full CarPlay frame within `60 ms` of the OEM clear hardware ACK (and runs standalone on cars without factory navigation);
  - Zero idle keepalive traffic or polling; a post-open HUD `Error` or `ErrorAck` releases the session and pauses retries for five seconds to give factory navigation room.
  - `--test-lanes` displays a test frame for eight seconds, then releases the session. In normal guidance mode, `[RGD]` logs state changes and packet counts without street names.

#### 4. [`src/apnl6_shim.c`](src/apnl6_shim.c) → `apnl6-hud-shim.so` (Optional, Asia-Nav OEM Preemption)
Read-only `LD_PRELOAD` observer (never alters factory MOST messages, spawns no threads, writes no files; activates only inside `/opt/navi/asia_navi/apnl6` with `pthread_once` init):
- Watches outgoing `0x0200 CCreateInstance (type == 0x08 HUD_TYPE_FRAME)` and `0x0201 CGetInstance ("TopFrame*")` plus `ResultAck` replies to learn exact top-level OEM Frame `InstanceID`s (`TopFrame`, `TopFrame2` speed-camera warnings, `TopFrame3` junction views) in bounded self-cleaning tables, ignoring child widgets;
- Emits non-blocking datagrams to `/tmp/hud_oem_obs.sock` after invoking real `vmostMostMsgSend()` when top-level OEM Frames toggle (`0x0204`), switch (`0x020E`), or release (`0x0203`), when shared child widgets are cleared/written (`0x0204(vis=0)`/`0x0210`/`0x0220`), and forwards `vmostd` `0x0C/0x0D/0x0F` hardware ACKs received by `apnl6`, enabling race-free selective yielding and fast restore; cars without factory navigation do not need this library.

#### 5. [`src/hud_probe.c`](src/hud_probe.c) & [`src/rgd_listen.c`](src/rgd_listen.c)
- `hud_probe`: diagnostic tool for inspecting MOST own address, `MPR`, auto-discovering `0x82/0x00` logical device address (`--status` / `--probe-read` / `--test-draw`, including a read-only `0x0C01 CHUDSelection` bitmask query during `--test-draw`), and streaming live bridge/shim logs (`--stream-logs`).
- `rgd_listen`: standalone decoder for `/tmp/carplay_rgd.sock` (`--redact` hides street and destination names). It binds the same receive address as `hud_bridge`; do not run the two receivers together.

---

## 6. Cross-Compilation

### Prerequisites
1. Install [Zig](https://ziglang.org/) (tested with `zig 0.17.1`).
2. Pull the two proprietary runtime libraries from your head unit's `/usr/local/lib/` (**kept local for cross-linking only; do not commit to public repos**):
   - `libvmostclient.so.1.6.0`
   - `libvmost.so.1.6.0`

### Build & Test

```bash
export RUNTIME_LIB=/path/to/entrynav2/usr/local/lib
./build.sh
```

`build.sh` runs:
1. Host-side unit tests (`tests/test_hud_render.c` and `tests/test_hud_bridge.c`, `-Wall -Wextra -Werror`);
2. ARMv7 cross-compilation via `zig cc -target arm-linux-gnueabihf.2.15 -mcpu=cortex_a15+neon` for `hud_probe`, `carplay-shim.so`, `apnl6-hud-shim.so`, `rgd_listen`, and `hud_bridge`;
3. `tests/check_diagnostic_assets.py` (enforces zero file-logging imports and stream-only logging) plus ELF machine/flag and `GLIBC_2.4`/`2.7` symbol verification.

---

## 7. Head-Unit Deployment (Prebuilt Package / Manual Setup)

> **Safety Rule**: **Never power off the ignition while `/` is mounted read-write (`rw`).** Always validate with the RAM-only trial first before installing persistently.

### Quick Install: Prebuilt Release Package (No Compilation Required)

End users on a matching head unit can download **`mini-carplay-hud-v0.14.11-entrynav2-armhf.tar.gz`** directly from **[GitHub Releases](https://github.com/cerary/mini-entrynav2-carplay-hud/releases/latest)** (contains the 4 stripped ARMv7 binaries, systemd unit templates, and `try-ram.sh` / `install.sh` / `uninstall.sh` scripts; zero proprietary OEM libraries).

> **⚠️ Firmware Compatibility Note**: The prebuilt archive was compiled and car-verified on a **2021 MINI F56 JCW (EntryNav2 / firmware `202005181837` / optical MOST HUD `0x82/0x00`)**. **If your head unit firmware, hardware variant, or regional navigation version differs, test with `sh try-ram.sh` first or build from source (Section 6) against your own head unit's `/usr/local/lib/`.** Both scripts run an on-unit dynamic linker pre-check and abort cleanly before touching `/` if libraries do not match.

**Prerequisites**: ENET cable connected to the vehicle OBD port with head-unit SSH enabled (`169.254.1.0`).

```sh
# 1. Copy the downloaded archive to /tmp on the head unit
scp mini-carplay-hud-v0.14.11-entrynav2-armhf.tar.gz root@169.254.1.0:/tmp/

# 2. SSH into the head unit and extract
ssh root@169.254.1.0
cd /tmp && tar -xzf mini-carplay-hud-v0.14.11-entrynav2-armhf.tar.gz
cd /tmp/mini-carplay-hud

# 3. [Recommended First] RAM-only trial (zero flash writes; reverts completely on reboot)
sh try-ram.sh
#    Start CarPlay navigation on your iPhone to confirm HUD rendering and OEM alert yielding

# 4. Once verified on your car, install persistently (/opt/hud-port + guarded systemd units)
sh install.sh

# 5. Confirm '/' is back to 'ro' before rebooting
grep ' / ' /proc/mounts
reboot
```

- **Uninstall**: run `sh /tmp/mini-carplay-hud/uninstall.sh`, verify `/` is `ro`, then `reboot`.

---

### Manual Deployment (From-Source Reference)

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
| **`v0.14.11`** (Current Stable) | • **Clean Shared-`TopFrame` OEM Alert Yield (Zero Overlap)**: Real-car captures confirmed Asia-region `apnl6` reuses shared `TopFrame (0x0001)` for speed-camera alerts, writing only `0x0002` text and one of `0x0005/0x0006` icon buffers; `hud_bridge` now tracks child widgets recently written by `apnl6` (2s window) and selectively hides untouched CarPlay widgets (`0x0003` distance, `0x0004` unit, `0x0009/0x000a` lanes, and the alternate double-buffered icon slot) on shared-frame `HUD_OEM_YIELD`, leaving the OEM warning pristine and restoring CarPlay cleanly afterward.<br>• **Hardware-ACK Driven Fast Restore (Replacing Fixed-Delay Timers)**: `apnl6-hud-shim.so` now invokes `g_real_send()` before emitting datagrams (eliminating the `vis=0/1` flush race), reports shared child touches (`HUD_OEM_EV_CHILD_TOUCH`), and forwards `apnl6`'s own `0x0C/0x0D/0x0F` hardware ACKs (`HUD_OEM_EV_HW_ACK`) from `shim_msg_cb`; `hud_bridge` tracks per-slot in-flight self-ACKs and restores `60 ms` after an OEM clear ACK (`200 ms` coalesce for `0x0210/0x0220` child touches so `apnl6`'s draw-to-`vis=1` gap never races, with a `1500 ms` safety fallback); street/maneuver updates self-heal `TopFrame` visibility and `CREATE_INSTANCE` wait is extended to `4500 ms` to avoid duplicate opens.<br>• **Protocol Compliance & Clean SSH Pipe Exit**: Constrained `0x021C FillMode` strictly to factory `{2, 3}`; `hud_probe --stream-logs` now watches `SIGHUP`, parent PID, and `STDOUT_FILENO` `POLLHUP\|POLLERR` to exit immediately on SSH disconnect (preventing orphaned processes from stalling EntryNav2's socket-activated `sshd@*.service` into `Result=timeout` and triggering `ResetManager` reboots); car-verified across 50+ min unplugged driving with zero reboots and zero HUD drops; `test_hud_bridge.c` expanded to **16** regression cases. |
| **`v0.13.42`** | • **Eliminate `CARPLAY` Disconnect/Reconnect Crash (`carplay-shim.so`)**: Acquire a proper COM reference on `ICinemoIAP*` via native `ICinemoIAP_AddRef` / `ICinemoIAP_Release`, eliminating use-after-free crashes when `CARPLAY` releases `ICinemoIAP` via vtable while the worker is retrying `StartRouteGuidanceUpdates`; replaced blocking `usleep` loops with a non-blocking `CLOCK_MONOTONIC` state machine so `g_ring` never stalls; parses existing `0x001E` `ComponentID` when present and guards all exported hooks with `g_is_carplay`.<br>• **Full Protocol Alignment for Non-Nav Vehicles**: Added automatic `0x82/0x00` `dev_addr` discovery via `0xFFFF`; fixed MHP open to match factory `0xF1/0x05 func=0x0000 op=0x0C` + `0xF1/0x06` listener; aligned `0x022B FRAME_ADD_ITEM` payload to `[frame_id, item_id, 0x00, role]` and `HUD_TYPE_TEXTAREA = 0x01` per factory `apnnavc`; switched `0x0204`/`0x020E`/`0x0219`/`0x021D`/`0x021E`/`0x0220` to factory `op=0x08` (`START_RESULT`), cutting redundant MOST RX ACKs by ~85%; added read-only `0x0C01 CHUDSelection` diagnostic query to `hud_probe --test-draw`.<br>• **Bridge & Observer Hardening (`hud_bridge` / `apnl6-hud-shim.so`)**: Converted `apnl6-hud-shim.so` to `pthread_once` init with bounded self-cleaning handle/instance tables and `0x0201 CGetInstance` tracking; isolated optional-widget `0x0F Error` during `g_hud_opening`, handled `vmost_fd` `POLLERR\|POLLHUP` to prevent 100% CPU spin, completed `0x020E` OEM yield/clear state transitions, reduced session open wait, eliminated initial blank-icon flash, warned on `0x0C04 0×0` size replies, and closed all sockets on `vmostConnect` failure.<br>• **Universal Boot Target & Safe Restart**: Switched `systemd/hud-bridge*.service` to `WantedBy=multi-user.target` for non-nav vehicles; documented safe `CARPLAY.service` stop/kill/start for `KillMode=none`; expanded `test_hud_bridge.c` to 10 regression cases. |
| **`v0.13.32`** | • **Exact OEM HUD Yield via `apnl6-hud-shim.so`**: Added a minimal read-only `LD_PRELOAD` observer (`src/apnl6_shim.c`, `include/hud_oem_obs.h`) for EntryNav2 Asia nav (`apnl6`) that passively taps `vmostConnect()` and `vmostMostMsgSend()`. It learns top-level OEM HUD Frame `InstanceID`s (`0x0200 CCreateInstance` with `type == 0x08 HUD_TYPE_FRAME`: `TopFrame`, `TopFrame2` speed-camera alerts, `TopFrame3` junction views) from `ResultAck`, ignoring child widget toggles, and notifies `hud_bridge` over non-blocking `/tmp/hud_oem_obs.sock` for instant yield (`vis=1`) and full-frame restore (`vis=0` / release).<br>• **Pure Event-Driven `hud_bridge` Cleanup**: Removed legacy `0x0205 CIsVisible` polling (`--poll-vis`), 12s idle forced redraws, dead keepalive timestamps, and 15s blind timeout restore. Kept OEM yield hold outside `HudSession` so CarPlay reconnects cannot drop yield state; zero idle MOST traffic on highways.<br>• **Zero On-Unit Log File Writes**: Switched all binaries to stream-only logging (fixed 64 KB in-memory ring + `/tmp/hud_log.sock`, `StandardOutput/Error=null` in `systemd` units) with compile-time verification in `tests/check_diagnostic_assets.py`.<br>• **Deployment & Tests**: Added `systemd/apnl6.service.d/` RAM & persistent drop-ins (with 3-try boot crash guard) and updated `build.sh` and `tests/test_hud_bridge.c`. |
| **`v0.13.16`** | • **Composite Lane + Arrow Layout**: Enlarged `0x5204` lane guidance (~1.6× taller) into the top `27px` band of `1.GuidingIcon` (`120×72`) aligned with the distance readout, and scaled/lowered the maneuver arrow into the bottom `45px`; expanded `HUD_MAX_POLYS` to `96`.<br>• **Text Sanitization & Nav-Source Switching**: Added `sanitize_street_text()` (strips non-BMP emoji, collapses newlines, caps at 24 chars), preserved cached names across empty delta updates, cleared stale maneuver/lane caches when switching nav apps (`Apple Maps <-> Amap`) or shortening routes, and added nearest-maneuver fallback.<br>• **Split-Hash Diff Rendering**: Separated `icon_hash`/`lane_hash` from `content_hash` so routine distance countdown ticks update only text areas without flickering or re-uploading the vector canvas.<br>• **Live Log Streaming & Bounded Shim Fallback**: Added `/tmp/hud_log.sock` (64 KB ring buffer) and `hud_probe --stream-logs` in `hud_bridge`, plus non-blocking log datagrams with a 32 KB bounded file fallback in `carplay-shim.so`.<br>• **OEM Yield Recovery & Clock-Skew Guard**: Fixed `uint64_t` underflow when `EXTERNAL CREATE` arrives during `vmostProcessMessages()`, and cleared `oem_preempted` after the 15s `[HUD_PROBE]` gentle restore when `0x0205` (`IsVisible`) receives no reply—preventing startup bursts from locking normal 1 Hz guidance into 15s updates; added `tests/test_hud_bridge.c`.<br>• *Historical open item (resolved in `v0.13.32`)*: OEM nav/speed-camera popup preemption is now handled cleanly via `apnl6-hud-shim.so` tracking top-level `TopFrame`/`TopFrame2`/`TopFrame3`. |
| **`d2d6598` / `ec7ee08`** | • Aligned `0x021E` circle/arc coordinate mapping strictly with EntryNav2's `0 = 3 o'clock, counter-clockwise` (`0.1°`) model across turns, U-turns, and roundabouts, with regression tests.<br>• Restored full bilingual architecture and module reference documentation. |
| **`4a1b063` / `dd0264b`** | • Added native `0x021E` hardware circles/arcs, roundabout base rings, `DestinationMan`-style arrival markers, and dual-arc S-curves for highway lane changes.<br>• Added `docs/hud_render_showcase.png` rasterized vector overview and real-car cockpit photos. |
| **`7e22fad` ~ `8671c7e`** | • Initial core port (`v0.13.5`): non-blocking `carplay-shim.so`, MHP/MOST `hud_bridge` with double-buffered rendering and UTF-16BE CJK support, `systemd` RAM/persistent templates, and PolyForm Noncommercial 1.0.0 license. |

---

## 10. Copyright & Noncommercial License

- **Copyright**: `Copyright (c) 2026 cerary. All rights reserved.`
- **Originality**: All pure-C source files in this repository are **original work written from scratch** by the author based on live vehicle captures and binary analysis, with zero third-party code or static image assets; `libvmostclient.so.1` and `libvmost.so.1` belong to your own head unit and are not distributed here.
- **License**: Licensed under **[PolyForm Noncommercial License 1.0.0](LICENSE)**:
  - ✅ **Permitted**: Personal study, research, inspection, noncommercial personal vehicle use, and noncommercial forks/modifications (must retain the original copyright notice and `LICENSE`).
  - ❌ **Commercial Use Prohibited**: Commercial use, bundling, paid retrofit/coding services, or commercial hardware/software distribution is strictly prohibited.

> **If you like this project, please drop a Star ⭐ — it really helps and motivates continued work!**
