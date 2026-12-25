# MINI EntryNav2 CarPlay → 原厂光学 MOST HUD 实时导航投射（`mini-entrynav2-carplay-hud`）

**语言 / Language：** [简体中文](README.md) | [English](README.en.md)

> **如果这个项目对你有帮助或启发，欢迎点击右上角点个 Star ⭐ 支持一下！**
>
> **姊妹项目**：如果你还想在 MINI F56 中控圆屏上原生显示 26+ 项车辆实时运动数据（水温/油温/G 值/扭矩功率/油耗/0–100 计时/方向盘转角，免 OBD 盒子），欢迎查看 **[MINI EntryNav2 JCW 全景运动仪表（`MINI-EntryNav2-JCW-Gauge`）](https://github.com/cerary/MINI-EntryNav2-JCW-Gauge)** —— 两套插件（含本项目的原生中控设置页 `CarPlayHudApp`）已同车联调长期稳定共存。
>
> **原创声明与非商业许可**：本项目全部纯 C / C++98 核心代码均由作者独立抓包分析与从零编写，仅允许个人学习、技术研究与非商业自用，**严禁用于任何商业用途**（详情见文末与 [LICENSE](LICENSE)）。

将 iPhone **CarPlay 实时导航引导（矢量转向/环岛/终点图标、出口角度与岔路、距离/单位、中文/英文路名、车道引导）** 实时投射到 **MINI F 系列 EntryNav2** 主机的原厂光学风挡抬头显示（MOST `FBlock 0x82 / Inst 0x00` `HUDTerminal`），并附带一套**原生 MINI 中控圆屏设置应用（`CarPlayHudApp` PluginApp）**，可在车机「MINI 互联应用」中通过旋钮/触屏免重启实时调整投屏开关、显示内容、配色、布局、5 秒风挡预览与运行状态。

> **🚗 车型适配与兼容性说明**：
> - 本项目所有渲染坐标、圆弧比例、实车配色校准、中规 `apnl6` 原厂测速/导航避让、原生中控设置页 `CarPlayHudApp` 及 `systemd` 部署脚本，**均基于 2021 款 MINI F56 JCW（EntryNav2 ARMv7 Linux 3.12.25 + 光学 MOST HUD）实车开发与验证**。
> - 其余 BMW / MINI EntryNav2 车型（尤其是欧美版 `EBNavigation`、非光学 MOST HUD 或不同固件版本）存在接口与服务差异，**请勿直接照搬，务必先用 `/tmp` 内存模式验证**。
>
> 本仓库仅包含车机端开源工程（`carplay-shim.so`、`apnl6-hud-shim.so`、`hud_bridge`、`hud_probe`、`rgd_listen`、`obd_probe`、渲染器、原生中控设置插件 `plugin-app/`、单元测试与部署模板），不含 Android 调试端 APK 与车机专有闭源库。
>
> **⚠️ 使用前置条件（请先阅读）**：
> - 本项目所有部署、运行库提取、交叉链接与服务注入操作，**均以“你的 EntryNav2 小主机已通过 ENET 开通 `root` SSH 登录权限”为绝对前提**（且车辆需原厂/已配置 CarPlay 与光学 MOST HUD）。
> - **出于主机厂版权、系统安全与合规原因，本仓库不提供任何开通/解锁车机 SSH `root` 权限的方法、工具、密钥或刷机教程**；未获取车机 SSH `root` 权限前，无法使用本仓库中的部署方案。

---

## 一、实车效果与矢量渲染预览

### 1. 挡风玻璃光学 HUD 实拍与矢量渲染总览

| 原厂光学 HUD 特写（中文路名 + 距离 + 箭头） | 中控 CarPlay 同步导航画面 | 驾驶位全景（HUD + 仪表 + 中控） |
| :---: | :---: | :---: |
| ![原厂HUD中文与箭头特写](docs/realcar_hud_closeup.jpg) | ![中控CarPlay导航画面](docs/realcar_carplay_screen.jpg) | ![实车驾驶位全景](docs/realcar_hud_cockpit.jpg) |

![EntryNav2 HUD 矢量渲染效果总览](docs/hud_render_showcase.png)

*上图由 `hud_render.c` 真实输出的 `0x021D` 多边形与 `0x021E` 圆弧/圆点指令直接光栅化生成，无任何静态图片素材。*

### 2. 中控原生设置 App 实拍（`CarPlayHudApp`）

安装可选的 `CarPlayHudApp` 原生 PluginApp 后，车机「**MINI 互联应用 → 智能手机应用**」下会出现与原厂界面风格一致的 **`CarPlay HUD`** 入口（自定义单色弹出式 HUD 图标，与 `MINI Stats`、`JCW Gauge` 同屏共存），所有配置即时生效并自动持久化保存：

| MINI 互联应用入口（与 `JCW Gauge` 同屏共存） | 首页（总开关、子菜单与桥接状态） | 显示内容（4 项开关 + 5 秒风挡预览） |
| :---: | :---: | :---: |
| ![MINI互联应用入口](docs/realcar_hud_app_menu.jpg) | ![CarPlay HUD 设置首页](docs/realcar_hud_app_main.jpg) | ![显示内容设置页](docs/realcar_hud_app_content.jpg) |
| **显示颜色（实车光学调校配色 + 5 秒预览）** | **显示布局（复合 / 原厂分栏 / 极简）** | **运行状态与维护（实时状态与包计数）** |
| ![显示颜色设置页](docs/realcar_hud_app_colors.jpg) | ![显示布局设置页](docs/realcar_hud_app_layout.jpg) | ![运行状态与维护页](docs/realcar_hud_app_status.jpg) |

*注：状态页实拍图为车机重启后正常在线状态（`桥接状态：在线` / `避让状态：已就绪（apnl6 已接入）` / `HUD：v0.15.3 · 已持久安装`）；设置首页图为刚装完插件等待重启前拍摄，故底行暂示「未运行」，重启拉起 `hud_bridge` 后即自动变为在线状态。*

---

## 二、设计原理与核心优势（基于 Apple iAP2 规范与 EntryNav2 原厂库）

本项目读取 iPhone 发出的 **Apple iAP2 Route Guidance** 导航字段，并用 **EntryNav2 原厂 MOST HUD** 的绘图指令显示。和先把动作转成少数固定图标的方案不同，同样是“右转”，HUD 仍能区分路口的实际出口角度，也能画出不该走的岔路。

### 1. 直接使用 Apple iAP2 导航字段
- **标准组件声明与主动订阅**：在 `NmeIAP2Message::Encode` 拦截 `0x1D01` (`IdentificationInformation`)，严格按 iAP2 规范顺序构造 `0x001E RouteGuidanceDisplayComponent`（`0x0000..0x0008`）并补充 `0x0006` (`0x5200/0x5203`) 与 `0x0007` (`0x5201/0x5202/0x5204`)；收到 `0x1D02 IdentificationAccepted` 后调用车机原生 `ICinemoIAP_StartRouteGuidanceUpdates`（已核对 `libNmeSDK.so` / `libNmeBaseClasses.so` / `libNmeVfs.so`）激活手机端实时引导。
- **路口和车道几何**：`0x5201` 提供路线状态、路名、目的地与距离；`0x5202` 提供 `ManeuverType`、`ExitAngle`（−180° 到 +180°）、`JunctionType`、`JunctionElementAngles[]` 与 `DrivingSide`；`0x5204` 提供各车道的位置、状态、可行方向及高亮方向。渲染器使用地图 App 实际下发的字段，不会从视频中推测缺失的车道。

### 2. 基于 EntryNav2 原厂库的原生光学 MOST HUD 矢量渲染
经逆向核验原厂 `libVMostAdapter.so`、`libvmostclient.so.1.6.0` 与 `libvmostcpp.so.1.6.0`，`hud_render.c` 直接生成 `HUDTerminal` (`FBlock 0x82 / Inst 0x00`, `MHP 0xF1/0x05`) 原生矢量指令：
- **自由角度平滑矢量化**：依据 `ExitAngle` 连续旋转主路径，结合等半径圆弧倒角与 `Open V-Chevron` 开口箭头，并将 `JunctionElementAngles[]` 绘制为暗色（默认 `HUD_COLOR_DIM = 3`，可在中控设置页切换颜色或隐藏）非行进岔路底图。
- **原生 `0x021E` 硬件圆弧与 `0x021D` 单块无缝多边形**：严格对齐原厂 `0x021E` 坐标系（`0 = 3 点钟逆时针`、`0.1°` 精度），用于转向圆角、环岛外环（`HUD_CIRCLE_FULL`）与路径高亮、掉头、高速变道与偏置终点的双切圆 **S 弯**（`HUD_CIRCLE_ARC`）及终点圆标（`HUD_CIRCLE_FILLED`）；辅助分叉与箭头头部采用 `0x021D` 多边形（实测稳定支持 38~58 顶点），消除拼接接缝。
- **三种可选显示布局与多车道引导**：支持 **复合大图**（默认，将 `0x5204` 车道放大合成在 `1.GuidingIcon` 顶部 `27px` 区域，与距离数字齐平）、**原厂分栏**（独立 `1.LaneGuidance` 条 + 满高 `72px` 箭头）与 **极简大箭头**（隐藏车道仅展示转向与距离），均可在车机中控实时切换并预览。
- **原厂 `DestinationMan` 风格到达终点与状态兜底**：对齐 `libVMostAdapter.so` 到达渲染规范，以 `0x021E HUD_CIRCLE_FILLED` 实心圆标配指向圆点的向上箭头呈现；同时支持 `ManeuverType = 10/12/24/25/27`（含左/右偏置 S 弯）及 `RouteState = 2 (Arrived)` 强制兜底（自动隐藏旧车道条并优先展示 `DestinationName`）。
- **原生中文/CJK 编码（`UTF-16BE`）**：遵循 `libvmostcpp.so.1.6.0` `writeMOSTString` 规则，纯 ASCII 走 `0x01` 编码，含中文或非 ASCII 自动编码为 `0x00` + **UTF-16 Big-Endian** + `0x0000`，在原厂风挡 HUD 清晰显示高德/Apple/百度中文路名与目的地。
- **纯事件驱动刷新与同进程原厂状态守卫避让**：`hud_bridge` 采用分级 `FNV-1a` 哈希对比（拆分 `icon_hash`/`lane_hash`/`content_hash`）与双缓冲切换，静止画面零冗余总线发包；短暂无路线状态有 2.5 秒防抖；配合 `apnl6-hud-shim.so` 实现**同进程状态守卫代理 + 零发包让屏 + 硬件回执恢复**：原厂预警启动时 `hud_bridge` 立即完全停发，由 `apnl6-hud-shim.so` 在 `apnl6` 同一 MHP packetizer 管线内同步还原被 CarPlay 改写过的原厂画笔属性（`0x0218`/`0x0219`/`0x021C`/`0x021B`）、强制对齐 `GuidingIcon` / `LaneGuidance` 双缓冲显隐、在 `apnnavc` 命中去重缓存跳过重画时重放缓存的原厂图标并隐藏未触碰的 CarPlay 残影控件，彻底根治原厂测速预警“橙色圆角外框变白”与“图标偶发不显示”；原厂退下并收到 `0x0C/0x0D`（含 `MHP 0x0300`）硬件回执后经 `250 ms` 合并窗口整帧恢复 CarPlay。会话建立后若收到 HUD 错误则释放会话并退避 5 秒。

---

## 三、已验证目标车型与车机平台规格

| 项目 | 实车验证版本 / 规格 |
|---|---|
| **车辆** | 2021 MINI F56 JCW（F 底盘，配原厂光学风挡 HUD） |
| **主机平台** | **EntryNav2**（`xse-j6-apn-entryevo`，TI Jacinto 6 ARMv7 Cortex-A15 + NEON，hard-float） |
| **Linux 内核** | `Linux 3.12.25-FR21.0` |
| **车机固件构建** | `202005181837` |
| **C 运行库 ABI** | `eglibc 2.15`（符号版本需兼容 `GLIBC_2.4` / `GLIBC_2.7`，`arm-linux-gnueabihf`） |
| **原厂 HUD 通道** | 光学 MOST 总线 `FBlock 0x82` (`HUDTerminal`), `Inst 0x00`（自动经 `0xFFFF` 探测逻辑地址，实车为 `0x0101`） |
| **HUD 画布规格** | `TopFrame` 容器 + `Distance`/`Unit`/`ComingStreet` 文本区 + `1.GuidingIcon` (`120×72`, 双缓冲) + `1.LaneGuidance` (`184×17`, 双缓冲) |
| **CarPlay 服务** | Cinemo `/usr/local/bin/CARPLAY`（`User=carplay` UID `1081`, `WatchdogSec=75`, `/var/run/vmost_sockstream`） |
| **中控原生应用框架** | EntryNav2 `HmiMain3D` + `/opt/hmi/data/ro/Plugins/CarPlayHudApp`（C++98 `bmw::PluginApp`，后台零轮询） |
| **持久化限制** | `/var/local` (`/dev/mmcblk0p2`) 为 `noexec,nosuid,nodev` 挂载，不可执行二进制（适合存放 `/var/local/data/CarPlayHudApp/hud.conf` 配置）；二进制持久化须使用独立受控目录（如 `/opt/hud-port/`）与 `/etc/systemd/system/` |

---

## 四、整体架构与实时数据流

```text
┌───────────────────┐     iAP2 (0x1D01/0x1D02/0x5200..0x5204)     ┌──────────────────────────────┐
│   iPhone CarPlay  │ ──────────────────────────────────────────► │  /usr/local/bin/CARPLAY      │
│ (Apple地图/高德等) │ ◄────────────────────────────────────────── │  + LD_PRELOAD carplay-shim.so│
└───────────────────┘   0x1D01 注入 0x001E + 0x5200 StartRGD      └──────────────┬───────────────┘
                                                                                 │
                                           trylock 环形队列 + 非阻塞状态机        │ SOCK_DGRAM (非阻塞)
                                           /tmp/carplay_rgd.sock (chmod 0666)    ▼
┌───────────────────┐     MOST 0x82/0x00 + MHP (0xF1/0x05)        ┌──────────────────────────────┐
│ 原厂光学风挡 HUD   │ ◄────────────────────────────────────────── │  hud_bridge + hud_render.c   │
│ (FBlock 0x82/00)  │   /var/run/vmost_sockstream (libvmostclient)│  (状态机 + 矢量/圆弧渲染)     │
└───────────────────┘                                             └────▲──────────────────▲──────┘
                                                                       │                  │
              （可选，中规原厂导航避让）    /tmp/hud_oem_obs.sock ──────┘                  │ /tmp/hud_ctl.sock (非阻塞)
              ┌───────────────────────────────┐                                           │ + /var/local/data/.../hud.conf
              │  /opt/navi/asia_navi/apnl6    │                    ┌──────────────────────┴──────────────┐
              │  + LD_PRELOAD apnl6-hud-shim  │                    │  HmiMain3D + CarPlayHudApp (可选)   │
              └───────────────────────────────┘                    │  (原生中控圆屏设置 PluginApp)        │
                                                                   └─────────────────────────────────────┘
```

### 为什么采用三端解耦（`carplay-shim.so` + `hud_bridge` + `CarPlayHudApp`）？
- **保护 `CARPLAY` 进程**：`/usr/local/bin/CARPLAY` 以普通用户 `carplay` (UID 1081) 运行，受 `WatchdogSec=75` 看门狗监控，**绝不能在 Cinemo iAP2 接收线程内执行阻塞操作或直接操作 MOST 总线**。`carplay-shim.so` 仅通过 `pthread_mutex_trylock` 将报文拷贝到环形队列，后台线程非阻塞投递给 `hud_bridge`，桥接停止或重启时绝不拖住 CarPlay。
- **保护 `HmiMain3D` 中控进程**：原生设置页 `CarPlayHudApp` 运行在车机主 UI 进程 `HmiMain3D` 内，**绝不直接碰 MOST 总线、后台零轮询**；所有配置变更仅以防抖方式原子写入 `/var/local/data/CarPlayHudApp/hud.conf` 并通过 `<= 30 ms` 非阻塞 `/tmp/hud_ctl.sock` 通知 `hud_bridge` 立即生效；即便 `hud_bridge` 未启动，设置页也可安全离线修改并保存配置。

---

## 五、目录结构与核心模块说明

```text
hud-port/
├── build.sh                          # Zig 交叉编译 + 全量主机单测 + 零落盘校验 + PluginApp 打包
├── docs/                             # 实车 HUD 照片、中控设置 App 实拍图与矢量渲染预览
├── include/
│   ├── iap2_rgd.h                    # iAP2 0x1D01 / 0x5200..0x5204 TLV 常量与大端读写辅助
│   ├── vmost_api.h                   # EntryNav2 libvmostclient.so.1 结构体与 0x82 HUDTerminal 功能码
│   ├── hud_config.h                  # 共享运行时配置、实车调校色板校验与 hud.conf 序列化/解析
│   ├── hud_render.h                  # RgdState 状态机、矢量多边形/文本帧结构定义
│   ├── hud_oem_obs.h                 # apnl6-hud-shim.so -> hud_bridge 原厂 Frame 避让事件协议
│   └── obd_proto.h                   # 只读双通道 OBD 诊断协议头（HSFZ + MOST 0x06/0xF0）
├── src/
│   ├── carplay_shim.c                # CARPLAY 进程 LD_PRELOAD 非阻塞 iAP2 钩子（COM 引用计数安全）
│   ├── apnl6_shim.c                  # 中规原厂导航 apnl6 事件驱动状态守卫代理（画笔镜像/快照重放/显隐对齐/回执上报）
│   ├── hud_bridge.c                  # 主桥接守护进程：MHP/MOST 会话、OEM 避让、动态配置与 --ctl 客户端
│   ├── hud_render.c                  # iAP2 状态机、3 种布局、硬件圆弧/多边形渲染与 UTF-16BE 编码
│   ├── hud_probe.c                   # MOST 0x82/0x00 只读探测 / 8 秒画图自检 / 0x0C01 诊断 / --stream-logs
│   ├── rgd_listen.c                  # /tmp/carplay_rgd.sock 实时抓包解码器（支持 --redact 脱敏）
│   ├── obd_proto.c                   # HSFZ / MOST 诊断编解码实现（只读白名单）
│   └── obd_probe.c                   # 只读双通道（HSFZ + MOST 0x06/0xF0）车机诊断探测工具
├── plugin-app/                       # 原生 EntryNav2 中控设置 PluginApp（CarPlayHudApp）
│   ├── src/
│   │   ├── bmw_framework.hpp         # 精简 C++98 EntryNav2 AppFramework / BasicString<uint16_t> ABI 声明
│   │   ├── hud_app_ids.hpp           # 状态/动作/模型/文本/共存 ID 单一事实源
│   │   ├── hud_storage.hpp           # 原子写 hud.conf + 3 次崩溃熔断保护（app-guard）+ 256 KB 轮转日志
│   │   ├── hud_ctl_client.hpp        # 非阻塞 AF_UNIX /tmp/hud_ctl.sock 客户端（<= 30 ms，零阻塞 HmiMain3D）
│   │   └── carplay_hud_app.cpp       # 5 页原生 RHMI 设置应用主体、脏差分模型缓存与聚焦驱动刷新
│   ├── res/
│   │   └── make_icon.py              # 纯 Python 标准库 6× 超采样生成 63×54 单色 MINI F56 弹出式 HUD 图标
│   ├── toolchain/
│   │   ├── hud_app_resources.py      # 生成 CarPlayHudApp.manifest / .xml / _ALL_Texts.zip / _ALL_Images.zip
│   │   └── hud_app_arm.py            # Zig ARMv7 交叉编译 + 离线动态符号/ABI 校验 + 打包 CarPlayHudApp.tar
│   ├── package/
│   │   ├── install.sh                # 车机端 PluginApp 安装脚本（链接预检、写入、sync 并恢复只读 /）
│   │   └── uninstall.sh              # 车机端 PluginApp 卸载脚本（支持 --purge 清理配置）
│   └── tests/
│       ├── test_hud_app_host.cpp     # PluginApp 状态机、持久化、旧配置迁移、熔断与 UTF-16 主机 C++98 单测
│       └── test_hud_app_resources.py # RHMI 资源包结构、1:1 动作绑定、图标尺寸与假根安装/卸载校验
├── tests/
│   ├── test_hud_render.c             # 渲染器、3 种布局、配色与 iAP2 状态机主机端单测
│   ├── test_hud_bridge.c             # 桥接调度器、控制协议与 OEM 避让主机端单测（42 组用例）
│   ├── test_apnl6_shim.c             # apnl6 状态守卫代理主机端硬件仿真单测（10 组用例）
│   ├── test_obd_probe.c              # OBD 只读白名单与双通道协议解析主机端单测
│   └── check_diagnostic_assets.py    # 编译期 ELF 校验（核心桥接与探针禁止落盘日志 API 与调试后门）
├── deploy/                           # 面向免编译直刷包的一键脚本（try-ram.sh / install.sh / uninstall.sh）
└── systemd/
    ├── hud-bridge.service            # hud_bridge 独立 systemd 服务模板（WantedBy=multi-user.target）
    ├── hud-bridge-persist.service    # 持久化桥接服务模板（/opt/hud-port，WantedBy=multi-user.target）
    ├── CARPLAY.service.d/
    │   ├── hud-shim.conf             # 内存态 (/run) CARPLAY 临时注入模板
    │   └── hud-shim-persist.conf     # 持久化 (/etc) 带 3 次崩溃自愈回退模板
    └── apnl6.service.d/
        ├── hud-oem-obs.conf          # 内存态 (/run) apnl6 原厂预警旁听模板（可选）
        └── hud-oem-obs-persist.conf  # 持久化 (/etc) apnl6 旁听模板（带 3 次崩溃自愈回退）
```

### 各模块详细职责

#### 1. [`src/carplay_shim.c`](src/carplay_shim.c) → `carplay-shim.so`
通过 `LD_PRELOAD` 注入 `/usr/local/bin/CARPLAY`（在 `pthread_once` 初始化及全部导出入口校验 `/proc/self/exe`，仅对 `CARPLAY` 进程生效，避免影响子进程）：
- **符号 Hook**（已对固件 `202005181837` 的 `libNmeSDK.so` / `libNmeBaseClasses.so` 验证）：
  - `CinemoCreateIAP`：捕获 `ICinemoIAP*` 实例指针，并通过原厂 `ICinemoIAP_AddRef` / `ICinemoIAP_Release` 在互斥锁下持有正式 COM 引用（新会话建立时释放旧引用），彻底避免 iPhone 断连/重连触发 `Close`/`Release` 时后台线程悬空指针崩溃（Use-After-Free）。
  - `NmeIAP2Message::Encode(NmeArray<uint8_t>&)`：拦截 `0x1D01` (`IdentificationInformation`)，自动追加 `0x0006` (`0x5200/0x5203`)、`0x0007` (`0x5201/0x5202/0x5204`) 与 `0x001E RouteGuidanceDisplayComponent`（支持复用原车 `ComponentID` 或动态分配唯一 ID，声明 `MaxLaneGuidanceStorageCapacity = 8`）。
  - `NmeIAP2Message::Decode(const uint8_t*, int)`：捕获 `0x1D02`、`0x1D03` 与全部 `0x52xx` 报文；收到 `0x1D02` 后由后台线程基于 `CLOCK_MONOTONIC` 非阻塞状态机触发 `ICinemoIAP_StartRouteGuidanceUpdates`；通过 **32 槽 × 4096B `pthread_mutex_trylock` 环形缓冲区** 异步转发至 `/tmp/carplay_rgd.sock`，绝不阻塞解码线程。

#### 2. [`src/hud_render.c`](src/hud_render.c)、[`include/hud_render.h`](include/hud_render.h) & [`include/hud_config.h`](include/hud_config.h)
纯 C 状态机与矢量渲染器，支持运行时动态读取 `HudConfig`（来自 `/var/local/data/CarPlayHudApp/hud.conf` 或 `/tmp/hud_ctl.sock` 实时指令）：
- **状态机与防抖**：支持 `route_state` `1/2/5/6` 及带有效转向的 `3/4`；`2500ms` 重算路防抖（`REROUTE_DEBOUNCE_MS`）；`0x5203` 立即清屏；过滤 `0xFFFFFFFF` 无效距离并支持公/英制单位格式化。
- **矢量多边形与 `0x021E` 原生圆弧（`HUD_MAX_POLY_PTS = 64`）**：
  - 覆盖自由角度转向与岔路、左右掉头、环岛（含 `DrivingSide` 方向适配）、高速变道双切圆 S 弯、原厂 `DestinationMan` 风格到达实心圆标；
  - 默认启用原生 `0x021E` 硬件平滑圆弧（`arc_poly_compat = 0`），经实车验证在「纯白 `0x04`」「经典橙 `0x0B`」「原厂绿 `0x02`」等主色下均平滑无锯齿。
- **实车光学色板校验（`hud_config.h`）**：经 MINI F56 实车及 `apnnavc` 11 槽色板验证，底层阻断会导致透明/黑洞挖空的槽位 `0x09`/`0x0A`；主箭头收敛为实车高辨识度三色（`纯白 0x04` / `经典橙 0x0B` / `原厂绿 0x02`），辅路/暗车道支持 `灰色 0x03` / `原厂绿 0x02` / `隐藏 0x00`。
- **三种显示布局**：
  - `HUD_LAYOUT_COMPOSITE`（复合大图，默认）：将 `0x5204` 车道放大约 `1.6×` 合成在 `1.GuidingIcon`（`120×72`）顶部 `27px`，下方 `45px` 等比显示转向箭头；
  - `HUD_LAYOUT_SPLIT`（原厂分栏）：独立使用 `1.LaneGuidance`（`184×17`）绘制车道条，下方 `1.GuidingIcon` 全 `72px` 满高显示转向箭头；
  - `HUD_LAYOUT_MINIMAL`（极简大箭头）：隐藏车道条，全 `72px` 满高突出转向箭头与距离。
- **中文路名编码与清洗**：`sanitize_street_text()` 过滤非 BMP Emoji 与控制符并截断至 24 字；`hud_encode_most_string()` 自动对含中文文本输出 `0x00` + **UTF-16 Big-Endian** + `0x0000`。

#### 3. [`src/hud_bridge.c`](src/hud_bridge.c) → `hud_bridge`
- 连接 `/var/run/vmost_sockstream`（`poll()` 驱动），同时监听 `/tmp/carplay_rgd.sock`（CarPlay 报文）、`/tmp/hud_oem_obs.sock`（`apnl6` 原厂预警旁听）、`/tmp/hud_ctl.sock`（设置 App 与 CLI 实时控制）、`/tmp/hud_log.sock`（64 KB 内存环形日志流，核心守护进程严格零落盘）。
- 启动时以只读 POSIX `open(O_RDONLY)` 自动加载 `/var/local/data/CarPlayHudApp/hud.conf`（也支持 `--config /path/to/hud.conf`、`--dev 0x0101`、`--ascii`、`--test-lanes [street_text]`）；收到控制命令后即时生效（例如在未导航时弹出 5 秒全套要素风挡预览，关闭总开关时立即释放 MOST HUD 会话让出原厂画面）。
- 内置 **`hud_bridge --ctl <CMD>`** POSIX `AF_UNIX` 命令行客户端（兼容 EntryNav2 精简 BusyBox 无 `nc -U` 的环境），支持全部 6 条实时控制命令：
  - `GET_STATUS`（查询桥接版本、HUD 会话、避让、`0x0C01`、`rx5201/5202/5204` 计数及全部当前配置）
  - `SET key=val ...`（如 `"SET primary_color=11 layout_mode=1"`）
  - `PREVIEW [1..15]`（默认 5 秒风挡预览）与 `PREVIEW_STOP`
  - `RESET_HUD`（重置 MOST HUD 会话）与 `RESET_DEFAULTS`（恢复默认参数）
- 分级 `FNV-1a` 哈希差异渲染 + 原厂共享 `TopFrame` 预警零发包避让（`2500 ms` 前奏静默保护，预警结束后 `MHP 0x0300` / `0x0C/0x0D` 硬件回执驱动 `250 ms` 合并整帧恢复）。

#### 4. [`src/apnl6_shim.c`](src/apnl6_shim.c) → `apnl6-hud-shim.so`（可选，中规原厂导航状态守卫与避让代理）
纯事件驱动 `LD_PRELOAD` 代理库（不启线程、不落盘、零堆分配、栈占用 `< 512 B`，仅对 `/opt/navi/asia_navi/apnl6` 生效）：
- 自动从 `0x0200 CCreateInstance` / `0x0201 CGetInstance` 及回包动态学习共享 `TopFrame`（及其子控件 `ComingStreet`/`Distance`/`Unit`/`1/2.GuidingIcon`/`1/2.LaneGuidance`）与其他顶层 `TopFrame*` 的精确 `InstanceID`（零硬编码）；
- **同进程 MHP 状态守卫**：针对 `apnnavc` 内存缓存每实例画笔属性（`0x0218`/`0x0219`/`0x021C`/`0x021B`）与双缓冲/去重状态导致的“橙色圆角框变白”和“同类预警丢图”根因，在 `apnl6` 自己的 `vmostMostMsgSend()` MHP packetizer 缓冲内同步补发被跳过属性、强制对齐 `GuidingIcon` / `LaneGuidance` 双缓冲显隐、在 `apnnavc` 跳过重画时重放自包含原厂图标快照（含 `2048 B` 总字节上限防溢），并在 `TopFrame` 亮屏前同包清理无关 CarPlay 控件、保底显示原厂写入文本；全过程零额外 flush、零额外 `0x0D` 回执、零跨进程竞态；
- 通过非阻塞 `/tmp/hud_oem_obs.sock` 上报顶层 Frame 显隐、子控件触碰及 `vmostd` `0x0C/0x0D`（含 `MHP 0x0300` 刷包）硬件回执，驱动 `hud_bridge` 立即零发包退让与结束后整帧恢复；无原厂导航车型无需加载。

#### 5. [`plugin-app/`](plugin-app/) → `CarPlayHudApp`（原生中控设置 PluginApp，可选）
基于 EntryNav2 原生 C++98 `bmw::PluginApp` 框架开发的车机中控设置应用（运行于 `HmiMain3D`），无需手机或电脑连接即可直接在车内旋钮/触屏调校 HUD：
- **架构与车机安全设计**：
  - **纯原生 MINI RHMI 控件**：严格复用原厂列表、勾选框、按钮与分割线风格，视觉与操控手感与原车系统一致；
  - **零 MOST I/O、后台零轮询**：不链接 `libvmost*`，离开页面回到后台后定时完全休眠（仅在页面聚焦或点击操作时经 `<= 30 ms` 非阻塞 `/tmp/hud_ctl.sock` 同步；停留在「运行状态与维护」页时按 `2 s` 刷新，5 秒预览倒计时按 `1 s` 刷新，配置变更 `500 ms` 防抖原子写盘），并采用脏差分缓存避免无效 Etch RPC 重绘；
  - **中文动态状态渲染**：针对 EntryNav2 `PluginApp::updateModel(id, const char*)` 仅按 Latin-1 解析的问题，动态状态行改用原厂 UTF-16 `bmw::BasicString<unsigned short>` 符号（`_ZN3bmw9PluginApp11updateModelEjRKNS_11BasicStringItEE`），清晰展示 `HUD：v0.15.8 · 已持久安装` 与 `CarPlay：已收到 N 条`；
  - **安全熔断、配置自动迁移与多插件共存**：内置 `app-guard`（连续 3 次启动未稳定运行满 120 秒自动禁用插件）与 `/var/local/data/CarPlayHudApp/app.disable` 应急开关；生命周期日志写入 `/var/local/data/CarPlayHudApp/carplay-hud-app.log`（自动 `256 KB` 轮转）；自动迁移旧版 `hud.conf` 废弃参数（如旧色槽 `5/6`、`arc_poly_compat=1`、`force_ascii=1`）；资源与连接 ID 独立分配（`connector=213`、`focus=32754`、`weight=215`、`image=57001`），与 `EntryAad`（`210`）及 `JCW Gauge`（`211`）完全零冲突共存。
- **5 大页面与功能一览**：
  1. **入口与首页（`CarPlay HUD`）**：位于「MINI 互联应用 → 智能手机应用」，带纯 Python 标准库生成的 `63×54` 单色 MINI F56 弹出式 HUD 图标；提供 **CarPlay HUD 投屏总开关**、四大子页入口与底部实时桥接状态。
  2. **显示内容**：独立勾选「多车道引导」「道路名称」「距离与单位」「原厂预警 / 导航避让」，并支持当前页一键触发 **「风挡预览（5 秒）」**。
  3. **显示颜色**：按 MINI F56 实车光学特性调校，一键轮切 **主箭头配色（纯白 / 经典橙 / 原厂绿）** 与 **辅路 / 暗车道配色（灰色 / 原厂绿 / 隐藏）**，支持当前页 **5 秒风挡预览**。
  4. **显示布局**：单选切换 **「复合大图（顶部车道 + 下方箭头）」「原厂分栏（独立车道条 + 满高箭头）」「极简大箭头（仅转向箭头 + 距离）」**，支持当前页 **5 秒风挡预览**。
  5. **运行状态与维护**：查看桥接服务运行状态、原厂预警避让状态、HUD 版本与持久安装/内存模式、CarPlay 实时包计数；提供 **「刷新运行状态」「重置 HUD 会话」「恢复默认设置」** 维护操作。

#### 6. 诊断与辅助工具（[`hud_probe`](src/hud_probe.c)、[`rgd_listen`](src/rgd_listen.c)、[`obd_probe`](src/obd_probe.c)）
- `hud_probe`：探测本机 MOST 地址、`MPR`、自动发现 `0x82/0x00` 逻辑地址（`--status` / `--probe-read` / `--test-draw`，含只读 `0x0C01 CHUDSelection` 查询）及 `--stream-logs` 实时流式查看桥接/Shim 日志。
- `rgd_listen`：独立解码 `/tmp/carplay_rgd.sock` 的 iAP2 报文（支持 `--redact` 路名脱敏；与 `hud_bridge` 共用 socket，不可同时运行）。
- `obd_probe`：严格只读双通道车机诊断探测工具（支持 HSFZ 与 MOST `0x06/0xF0` 诊断通道，仅允许 UDS `0x01`/`0x22`/`0x19 01|02`，绝不发送清码/写配置/会话切换命令，且绝不调用 `vmostDebugFilterOpen()`）。

---

## 六、交叉编译

### 依赖准备
1. 安装 [Zig](https://ziglang.org/)（实测使用 `zig 0.17.1`）与 Python 3（仅需标准库，无需安装额外第三方 Python 包）。
2. 从车机 `/usr/local/lib/` 提取以下两个运行时共享库（**仅供本地交叉链接使用，请勿提交到公开仓库**）：
   - `libvmostclient.so.1.6.0`
   - `libvmost.so.1.6.0`
3. （可选，仅构建原生中控设置页 `CarPlayHudApp.tar` 时需要）准备本车机只读库打包 `runtime.tar`（包含 `/opt/hmi/lib/libAppFramework.A.so`、`libCoreFramework.A.so` 与 `/lib/` 基础系统库）以及 `llvm-readelf`、`llvm-ifs` 供离线符号与 ABI 校验（**严禁将 `runtime.tar` 提交到公开仓库**）。

### 编译与单元测试

```bash
export RUNTIME_LIB=/path/to/entrynav2/usr/local/lib
# 可选：同时编译并离线校验 CarPlayHudApp.tar
export RUNTIME_TAR=/path/to/entrynav2/runtime.tar
./build.sh
```

`build.sh` 会依次执行：
1. 主机端编译并运行全部 6 套单元测试（`-Wall -Wextra -Werror`）：`tests/test_hud_render.c`、`tests/test_hud_bridge.c`（42 组用例）、`tests/test_apnl6_shim.c`（10 组用例）、`tests/test_obd_probe.c`、`plugin-app/tests/test_hud_app_host.cpp`（C++98）与 `plugin-app/tests/test_hud_app_resources.py`；
2. 使用 `zig cc -target arm-linux-gnueabihf.2.15 -mcpu=cortex_a15+neon` 编译 `hud_probe`、`carplay-shim.so`、`apnl6-hud-shim.so`、`rgd_listen`、`hud_bridge` 与 `obd_probe`；
3. 运行 `tests/check_diagnostic_assets.py` 校验核心桥接与探针零落盘日志约束，并检查 ELF 架构（ARM EABI5 hard-float）与 GLIBC 符号版本（仅依赖 `GLIBC_2.4` / `2.7`）；
4. 若检测到 `RUNTIME_TAR`，自动调用 `plugin-app/toolchain/hud_app_arm.py` 编译 `libCarPlayHudApp.so`、生成 RHMI 资源包、执行离线动态依赖与符号逐项校验，并输出 `build/CarPlayHudApp.tar`。

---

## 七、车机部署（Release 免编译直刷 / 手动部署）

> **安全铁律**：**绝对不要在根分区 `/` 处于 `rw`（读写）状态时熄火断电！** 无论哪种方式，**都务必先用纯内存模式试跑验证核心桥接，确认本车兼容后再做持久化安装。**
>
> **升级提示（从 `v0.14.x` / `v0.15.3` / `v0.15.5` 升级用户）**：核心桥接包包含本次核心改造的 `apnl6-hud-shim.so` 状态守卫代理与 `hud_bridge v0.15.8`，请务必完整更新核心包并重启 `apnl6` 与 `hud_bridge`（`v0.15.5` 已装 `CarPlayHudApp` 无需重复安装，从 `v0.14.x`/`v0.15.3` 升级用户建议一并更新 `CarPlayHudApp`）。

### 1. 核心桥接：下载 Release 免编译直刷包（普通用户推荐）

不想配置 Zig 交叉编译环境的普通用户，可直接到 **[Releases 最新版](https://github.com/cerary/mini-entrynav2-carplay-hud/releases/latest)** 下载预编译核心包 **`mini-carplay-hud-v0.15.8-entrynav2-armhf.tar.gz`**（仅含 4 个已 strip 的 ARMv7 核心二进制、systemd 模板与一键脚本 `try-ram.sh` / `install.sh` / `uninstall.sh`，不含任何原厂闭源库）。

> **⚠️ 版本兼容性提示**：Release 预编译包基于 **2021 MINI F56 JCW（EntryNav2 / 固件 `202005181837` / 光学 MOST HUD `0x82/0x00`）** 编译并实车验证。**如果你的车机版本、固件或地区版本不同，务必先执行 `sh try-ram.sh` 内存无痕试跑，或按第六节使用你自己车机的 `/usr/local/lib/` 自行编译。** 脚本内置动态链接库预检，不兼容会自动中止且不改动系统分区。

**前置条件**：电脑通过 ENET 线连接车机 OBD 口，且车机已开启 SSH（默认 IP `169.254.1.0`）。

```sh
# 1. 在电脑终端将下载好的核心直刷包传到车机 /tmp
scp mini-carplay-hud-v0.15.8-entrynav2-armhf.tar.gz root@169.254.1.0:/tmp/

# 2. SSH 登录车机并解压
ssh root@169.254.1.0
cd /tmp && tar -xzf mini-carplay-hud-v0.15.8-entrynav2-armhf.tar.gz
cd /tmp/mini-carplay-hud

# 3. 【强烈推荐先做】纯内存无痕试跑（不改动只读分区，熄火/重启即恢复原厂）
sh try-ram.sh
#    此时在 iPhone CarPlay 里发起导航，确认挡风玻璃 HUD 显示与原厂预警避让均正常
#    也可用内置命令查询桥接状态或触发 5 秒风挡预览：
#    /tmp/hud_bridge --ctl GET_STATUS
#    /tmp/hud_bridge --ctl "PREVIEW 5"

# 4. 确认本车兼容后，执行持久化安装（写入 /opt/hud-port 与 /etc/systemd/system，自带 3 次异常回退保护）
sh install.sh

# 5. 务必确认根分区已恢复只读（ro）后再重启车机生效
grep ' / ' /proc/mounts
reboot
```

- **一键卸载核心桥接恢复原厂**：运行 `sh /tmp/mini-carplay-hud/uninstall.sh`，确认 `/` 回到 `ro` 后 `reboot`。

### 2. 原生中控设置 App（`CarPlayHudApp`，可选）

完成 `v0.15.8` 核心桥接部署并验证后，可直接从 **[Releases 最新版](https://github.com/cerary/mini-entrynav2-carplay-hud/releases/latest)** 下载 **`CarPlayHudApp-v0.15.8-entrynav2-armhf.tar`**（或使用第六节自行编译生成的 `build/CarPlayHudApp.tar`）：

```sh
# 1. 在电脑终端将 CarPlayHudApp 包传至车机 /tmp
scp CarPlayHudApp-v0.15.8-entrynav2-armhf.tar root@169.254.1.0:/tmp/

# 2. SSH 登录车机并解压（压缩包内自带顶层 CarPlayHudApp/ 目录）
ssh root@169.254.1.0
cd /tmp && tar -xf CarPlayHudApp-v0.15.8-entrynav2-armhf.tar

# 3. 执行安装脚本（自带清单完整性校验、动态符号预检，写后自动 sync 并恢复 / 为 ro）
cd /tmp/CarPlayHudApp && sh install.sh

# 4. 务必确认根分区已恢复只读（ro）后再重启车机加载新 PluginApp
grep ' / ' /proc/mounts
reboot
```

重启后进入中控 **「MINI 互联应用 → 智能手机应用 → CarPlay HUD」** 即可免 SSH 直接调整投屏开关、显示内容、颜色、布局与 5 秒风挡预览。

- **卸载设置 App**：执行 `sh /tmp/CarPlayHudApp/uninstall.sh`（默认保留 `/var/local/data/CarPlayHudApp/hud.conf` 个人配置；追加 `--purge` 可连同配置目录一并清除），确认 `/` 为 `ro` 后 `reboot`。
- **免改 `/` 应急禁用开关**：若需临时停用插件而不改动只读根分区，直接执行 `touch /var/local/data/CarPlayHudApp/app.disable` 并重启即可；插件自身亦内置连续 3 次未满 120 秒异常启动自动熔断保护（`app-guard`）。

---

### 3. 手动方式（自行编译后核心桥接参考）

- **方案 A：纯内存临时测试（熄火/重启即恢复原厂）**

> **⚠️ 切勿直接执行 `systemctl restart CARPLAY.service`！**
> EntryNav2 原厂 `CARPLAY.service` 配置了 `KillMode=none`，直接 `restart` 不会结束正在运行的老 `CARPLAY` 进程；新实例启动后注册 MOST `0x24/0x70` 会因重复注册抛出 `vmostcpp::RegistrationException (VMOST_ERR_DUPLICATE)` 并触发 **`SIGABRT`（core-dump）**。必须先 `stop` 并等待旧进程完全退出后再 `start`。

```sh
# 1. 上传到 /tmp（先可选用 hud_probe --probe-read / --test-draw 验证 HUD 通道；不传地址会自动通过 0xFFFF 探测真实 dev_addr）
#    中规带原厂导航车型可同步上传 build/apnl6-hud-shim.so 并复制 systemd/apnl6.service.d/hud-oem-obs.conf 到 /run/systemd/system/apnl6.service.d/
scp build/hud_bridge build/carplay-shim.so build/hud_probe build/rgd_listen root@169.254.1.0:/tmp/

# 2. 在车机 SSH 中安装纯内存 systemd drop-in 并安全重启 CARPLAY
chmod 0755 /tmp/hud_bridge /tmp/carplay-shim.so /tmp/hud_probe /tmp/rgd_listen
cp systemd/hud-bridge.service /run/systemd/system/hud-bridge.service
mkdir -p /run/systemd/system/CARPLAY.service.d
cp systemd/CARPLAY.service.d/hud-shim.conf /run/systemd/system/CARPLAY.service.d/hud-shim.conf
systemctl daemon-reload
systemctl start hud-bridge.service

# 先停服务并清掉旧 CARPLAY 进程（规避 KillMode=none 导致的 VMOST_ERR_DUPLICATE SIGABRT）
systemctl stop CARPLAY.service || true
for p in $(pidof CARPLAY 2>/dev/null); do kill -TERM "$p" 2>/dev/null || true; done
i=0; while [ "$i" -lt 25 ] && [ -n "$(pidof CARPLAY 2>/dev/null)" ]; do sleep 0.2 2>/dev/null || sleep 1; i=$((i + 1)); done
for p in $(pidof CARPLAY 2>/dev/null); do kill -KILL "$p" 2>/dev/null || true; done
sleep 1
systemctl start CARPLAY.service
```

- **方案 B：受控持久化（开机自启）**
  `/var/local` 挂载含 `noexec`，不可运行二进制。需将产物放入 `/opt/hud-port/`，将 `systemd/hud-bridge-persist.service`（`WantedBy=multi-user.target`，兼容无原厂导航车型）与自带 `/tmp/.hud_shim_tries` **3 次启动崩溃自动回退原厂 `CARPLAY`** 的 `hud-shim-persist.conf` 写入 `/etc/systemd/system/`（中规带原厂导航车型可额外安装 `apnl6-hud-shim.so` 与 `systemd/apnl6.service.d/hud-oem-obs-persist.conf`），最后务必 `sync && mount -o remount,ro /` 确认回到只读。

---

## 八、地图 App 实测表现

| 导航 App | 转向箭头/距离/中文路名 | 多车道引导 (`0x5204`) | 说明 |
|---|---|---|---|
| **Apple 地图** | 正常 | **支持**（接近复杂路口自动弹出 2~8 车道） | 完整下发 `0x5201` + `0x5202` + `0x5204` |
| **高德地图** | 正常 | **暂不显示** | 实测的高德 iOS 版本在中控屏自绘车道线，**未通过 iAP2 下发 `0x5204`** |
| **百度地图** | 正常 | 协议支持 `0x5204` | 依赖版本下发情况 |

---

## 九、版本演进与更新说明

| 版本 / 提交 | 核心优化与改进项 |
|---|---|
| **`v0.15.8`**（当前稳定版） | • **根治原厂测速/电子眼预警“橙色圆角外框变白”与“预警图偶发不显示”（`apnl6-hud-shim.so` 状态守卫代理）**：深度反汇编原厂 `apnnavc` 证实其内部维护了每实例画笔属性差分缓存（`GudingIcon1/2_LineColor / LineWidth / FillMode / FillColor`，仅开机清零，`0x0220` 不重置）、双缓冲前景指针及同类图标去重缓存；当 CarPlay 导航往共享 `0x0005/0x0006` 写入白色（`0x04`）箭头或翻页后，`apnnavc` 下次画橙色（`0x0B`）摄像头外框会命中缓存跳过 `0x0218`/`0x021B` 导致外框变白，或在连续同类预警时跳过重画导致丢图。现升级 `apnl6-hud-shim.so` 为**纯事件驱动、同进程 MHP packetizer 保序状态守卫代理**（零额外 flush、零额外 `0x0D` 回执、零堆分配、栈 `< 512 B`）：动态学习共享 `TopFrame` 全部子控件实例 ID，实时镜像原厂 4 项画笔属性并在第一笔 `0x021D/0x021E/0x021F/0x0215` 前自动补发被跳过属性，在 `0x020E` 翻页后强制对齐 `GuidingIcon` / `LaneGuidance` 双缓冲显隐，并在 `TopFrame` 亮屏前（`0x0204` 与 `0x020E` 统一守卫）自动重放被 `apnnavc` 复用的自包含原厂图标快照（带 `2048 B` 总字节上限防溢）、同包隐藏无关 CarPlay 控件且保底显示原厂写入的文本控件（兼容 CarPlay 关 `show_street`/`show_distance` 与高优队列乱序）。<br>• **`hud_bridge` 零发包避让与快速恢复加固**：共享 `TopFrame (0x0001)` 预警激活期间彻底 hands-off 零 MOST 发包，消除跨进程并发写/刷包冲突；预警前奏（`HUD_OEM_SHARED_HIDE` / 子控件写操作）进入 `2500 ms` 静默保护窗；预警结束后原厂补发 `0x0204(child, 0)` 善后不再把 `250 ms` 硬件回执快速恢复误拉长为 `2500 ms` 冻结。<br>• **实车验证与自动化测试**：2021 MINI F56 JCW 路试实眼确认原厂橙色测速摄像头标识完整正确无变白无丢图；新增 `tests/test_apnl6_shim.c`（**10 组**硬件仿真回归用例）并扩充 `tests/test_hud_bridge.c` 至 **42 组**用例，`build.sh` 集成全量 6 套主机单测与零落盘 ELF 校验。 |
| **`v0.15.5`** | • **原厂电子眼清屏 `MHP 0x0300` 刷包回执秒级恢复（消除 `1500 ms` 超时等待）**：对照原厂 `apnnavc` 反汇编确认 F56 光学 HUD 对封包类 `OpType=0x08`（`0x0204`/`0x020E`/`0x0220`）不返回独立 `0x0D` 回执，而是在 `vmostMostPacketizerFlush()` 后统一返回 `func=0x0300 op=0x0D`；`apnl6-hud-shim.so` 新增拦截 `vmostMostPacketizerFlush` 精确配对原厂刷包回执，`hud_bridge` 同步追踪自身 `inflight_flush` 过滤自发回执，在原厂电子眼消失后直接进入 `60 ms` 合并窗口快速恢复。<br>• **共享 `TopFrame` / 多图层事件驱动避让全链路加固**：支持多原厂 Frame 叠加计数、共享 `TopFrame` 被 CarPlay 隐藏控件主动 `0x0204(inst, 1)` 放行、~`50 ms` 准备窗 `hud_session_close` 保护、`apnl6` 重启 `HUD_OEM_EV_RESET` 自愈、`0x020E` `inst_off=0x0000` 回执匹配与双缓冲 `icon_front` 同步、`0x0215`（`CImageAddBitmap`）子控件识别与外部 `ErrorAck` 过滤、运行期动态切换 `oem_yield` 即时对齐，以及隐藏文本控件零冗余 `0x0210` 写入。<br>• **`CarPlayHudApp` 跨生命周期安全与 `carplay-shim.so` 加固**：`CarPlayHudApp` 引入带不可变代数令牌的 `RunnableRing` 隔离 `HmiMain3D` `onFinalize -> onInit` 残留定时器，补齐 `writeFileAtomically` 全链路 I/O 校验与进程相对 `monoSec()` 防 32 位溢出；`carplay-shim.so` 加固互斥锁/原子标志、`SOCK_CLOEXEC`+`MSG_NOSIGNAL` 并将无线 iAP2 `StartRouteGuidanceUpdates` 重试上限提升至 5 次；`CARPLAY.service` 持久化 drop-in 移除 `/tmp/carplay_rgd.sock` 启动竞态门槛。<br>• **回归测试扩充**：`test_hud_bridge.c` 扩充至 **41 组**场景并新增 `RunnableRing` / 原子写盘单测，全套 C/C++ 主机单测通过 ASan/UBSan 零告警校验。 |
| **`v0.15.3`** | • **新增原生 MINI 中控圆屏设置 App（`CarPlayHudApp` PluginApp）**：在 `plugin-app/` 下从零实现 C++98 原生 EntryNav2 `bmw::PluginApp`，进入「MINI 互联应用 → 智能手机应用 → CarPlay HUD」即可免 SSH 实时调整 **投屏总开关、显示内容（多车道/路名/距离/原厂避让）、显示颜色、显示布局（复合大图/原厂分栏/极简大箭头）、5 秒风挡预览** 与 **运行状态/会话重置/恢复默认**；零 MOST I/O、后台零轮询、脏差分刷新，内置 3 次未满 120 秒崩溃熔断保护（`app-guard`）与 `app.disable` 开关，独立共存 ID 与 `JCW Gauge` 同屏零冲突。<br>• **实车 + `apnnavc` 11 槽色板校准与平滑硬件圆弧**：实车逐槽验证 MINI F56 光学 HUD `0x82/0x00` 色板，底层自动屏蔽不可见挖空槽 `0x09`/`0x0A`，将设置页收敛为高辨识度三主色（`纯白 0x04` / `经典橙 0x0B` / `原厂绿 0x02`）与三辅路色（`灰色 0x03` / `原厂绿 0x02` / `隐藏 0x00`），默认保持原生 `0x021E` 平滑硬件圆弧（`arc_poly_compat=0`），并自动迁移旧版 `hud.conf` 废弃项。<br>• **动态配置通道、UTF-16 状态与专属图标**：新增共享 `include/hud_config.h`、原子持久化 `/var/local/data/CarPlayHudApp/hud.conf`、非阻塞 `/tmp/hud_ctl.sock` 控制协议（`GET_STATUS`/`SET`/`PREVIEW`/`PREVIEW_STOP`/`RESET_HUD`/`RESET_DEFAULTS`）及 `hud_bridge --ctl <CMD>` POSIX 客户端（适配 BusyBox 无 `nc -U`）；动态中文状态行采用 EntryNav2 原生 UTF-16 `BasicString<unsigned short>` 渲染（显示 `HUD：v0.15.3 · 已持久安装` / `CarPlay：已收到 N 条`）；`res/make_icon.py` 纯 Python 标准库 6× 超采样生成 `63×54` 单色 MINI F56 弹出式 HUD 图标。<br>• **只读双通道探测与全量测试**：新增严格只读 `obd_probe`（HSFZ + MOST `0x06/0xF0`）；`test_hud_bridge.c` 扩充至 **19 组**用例，`build.sh` 集成 5 套主机单测与可选 `RUNTIME_TAR` 离线 ABI 校验打包 `CarPlayHudApp.tar`；2021 MINI F56 JCW 实车验证核心桥接与中控设置 App 均稳定正常。 |
| **`v0.14.11`** | • **原厂共享 `TopFrame` 预警精准退让（彻底消除图标套框与距离重叠）**：实车抓包确认中规 `apnl6` 弹出“限速摄像头”等预警时复用共享 `TopFrame (0x0001)`，仅改写 `0x0002` 文字与 `0x0005/0x0006` 其中一块图标缓冲；`hud_bridge` 现记录原厂近 2 秒内写入的子控件，在共享 `TopFrame` 触发 `HUD_OEM_YIELD` 时自动隐藏原厂未碰的 CarPlay 残留控件（`0x0003` 距离、`0x0004` 单位、`0x0009/0x000a` 车道线及另一块双缓冲图标），完整保留原厂预警画面，退下后再全量恢复。<br>• **硬件回执驱动的毫秒级恢复（取代固定延时盲等）**：`apnl6-hud-shim.so` 改为先执行 `g_real_send()` 再发通知（根治 `vis=0/1` 发送竞态），新增共享子控件触碰事件（`HUD_OEM_EV_CHILD_TOUCH`）并在 `shim_msg_cb` 直接转发 `vmostd` 发回给 `apnl6` 的 `0x0C/0x0D/0x0F` 硬件回执（`HUD_OEM_EV_HW_ACK`）；`hud_bridge` 维护每槽位自发在途计数，收到原厂清屏回执后 `60 ms` 合并秒恢复（子控件触碰回执 `200 ms` 合并防抢跑，另设 `1500 ms` 兜底超时）；路名/动作变化时自动自愈 `TopFrame` 可见性，`CREATE_INSTANCE` 等待扩至 `4500 ms` 杜绝重复建链。<br>• **协议合规与 SSH 管道退出加固**：修正 `0x021C FillMode` 严格限定在原厂 `{2, 3}`；`hud_probe --stream-logs` 增加 `SIGHUP`、父进程退出与 `stdout` `POLLHUP\|POLLERR` 监听，防止 SSH 断开时残留进程拖超时 EntryNav2 `sshd@*.service` 触发 `ResetManager` 重启；实车不插线连续运行 50+ 分钟零重启、零 HUD 消失验证通过；`test_hud_bridge.c` 扩充至 **16 组**回归单测。 |
| **`v0.13.42`** | • **根治 `CARPLAY` 断连/重连潜在崩溃（`carplay-shim.so`）**：通过原厂 `ICinemoIAP_AddRef` / `ICinemoIAP_Release` 持有正式 COM 引用计数，彻底消除 `CARPLAY` 经 vtable 释放 `ICinemoIAP*` 后后台线程调用 `StartRouteGuidanceUpdates` 的 Use-After-Free 风险；将后台 `StartRGD` 改为基于 `CLOCK_MONOTONIC` 的非阻塞状态机避免队列阻塞丢包；支持解析已有 `0x001E` 的真实 `ComponentID` 并在全部导出入口校验 `CARPLAY` 进程。<br>• **无原厂导航车型全链路协议对齐**：新增 `0x82/0x00` 逻辑地址 `0xFFFF` 自动发现；修正 MHP 建链报文为原厂 `0xF1/0x05 func=0x0000 op=0x0C` 并补齐 `0xF1/0x06` 监听；对照原厂 `apnnavc` 修复 `0x022B FRAME_ADD_ITEM` 载荷为 `[frame_id, item_id, 0x00, role]` 与 `HUD_TYPE_TEXTAREA = 0x01`；将 `0x0204`/`0x020E`/`0x0219`/`0x021D`/`0x021E`/`0x0220` 统一对齐原厂 `op=0x08` (`START_RESULT`)，显著降低 MOST 回包负载；`hud_probe --test-draw` 新增只读 `0x0C01 CHUDSelection` 诊断。<br>• **桥接与旁听稳定性加固（`hud_bridge` / `apnl6-hud-shim.so`）**：`apnl6-hud-shim.so` 改为 `pthread_once` 初始化、有界自清理 handle/inst 表并新增 `0x0201 CGetInstance` 监听；`hud_bridge` 隔离开启会话期间可选控件 `0x0F Error`、补齐 `vmost_fd` `POLLERR\|POLLHUP` 防空转与 `0x020E` 完整避让状态机、缩短建链等待、消除首帧空画布闪烁并完善 `0x0C04 0×0` 告警与失败退出 socket 清理。<br>• **通用开机自启与安全重启**：`systemd/hud-bridge*.service` 切换为 `WantedBy=multi-user.target` 兼容无原厂导航车型；文档补全 `CARPLAY.service` `KillMode=none` 安全重启步骤；`test_hud_bridge.c` 扩充至 10 组回归单测。 |
| **`v0.13.32`** | • **原厂导航 / 测速预警精准避让（`apnl6-hud-shim.so`）**：新增极简只读 `LD_PRELOAD` 旁听库（`src/apnl6_shim.c`、`include/hud_oem_obs.h`），被动拦截 EntryNav2 中规导航 `apnl6` 的 `vmostConnect()` 与 `vmostMostMsgSend()`；自动从 `0x0200 CCreateInstance (type=0x08 HUD_TYPE_FRAME)` + `ResultAck` 学习顶层原厂 Frame（`TopFrame`、`TopFrame2` 测速拍照预警、`TopFrame3` 路口视图）的精确 `InstanceID`，完全过滤子控件干扰，并通过非阻塞 Unix Socket `/tmp/hud_oem_obs.sock` 毫秒级通知 `hud_bridge` 让屏停画与自动整帧恢复。<br>• **纯事件驱动与精简去冗余（`hud_bridge`）**：彻底移除失效的 `0x0205 CIsVisible` 轮询（`--poll-vis`）、12 秒空闲全量强刷、死保活时间戳与 15 秒盲猜超时恢复；OEM 避让状态独立于 `HudSession`，CarPlay 重连或路线结束不丢状态；高速无更新时零总线发包。<br>• **车机全链路零日志落盘**：`hud_bridge` 仅使用固定 64 KB 内存环形缓冲 + `/tmp/hud_log.sock` 按需流式回传，`systemd` 模板均设 `StandardOutput/Error=null`；新增 `tests/check_diagnostic_assets.py` 编译期自动校验。<br>• **部署模板与单测**：新增 `systemd/apnl6.service.d/` 临时与持久化 drop-in（带 3 次异常重启退回保护），同步更新 `build.sh` 与宿主机 C 单测 `tests/test_hud_bridge.c`。 |
| **`v0.13.16`** | • **复合布局与尺寸放大**：将多车道条合成到 `1.GuidingIcon`（`120×72`）顶部 `27px` 区域（高度提升约 `1.6×` 且与距离对齐），下方 `45px` 缩放展示转向箭头，`HUD_MAX_POLYS` 扩至 `96`。<br>• **文本清洗与跨导航切换**：新增 `sanitize_street_text()` 过滤非 BMP Emoji 与换行并截断至 24 字；忽略空路名增量覆盖；切换 Apple/高德等导航源或新路线更短时自动清理旧动作与车道缓存，并增加最近动作回退。<br>• **分级哈希差异渲染**：拆分 `icon_hash`/`lane_hash` 与 `content_hash`，日常倒计时仅更新文本，减少无效矢量重绘。<br>• **实时日志流与 Shim 有界兜底**：`hud_bridge` 新增 `/tmp/hud_log.sock`（64 KB 环形缓冲）与 `hud_probe --stream-logs` 实时回传；`carplay-shim.so` 日志改走非阻塞数据报并在离线时限制 32 KB 回滚。<br>• **原厂让权超时恢复与时钟修复**：修复 `EXTERNAL CREATE` 触发时 `tnow` 无符号下溢立即误恢复的竞态；在车机 `0x0205`（`IsVisible`）无回复时，15 秒温和恢复后自动清除 `oem_preempted`，避免整趟行程被锁死在 15 秒刷新一次；新增 `tests/test_hud_bridge.c` 调度器主机单测。<br>• *历史待验证项（已于 `v0.13.32` 解决）*：原厂导航/测速预警弹窗的检测与让权已通过 `apnl6-hud-shim.so` 监听顶层 `TopFrame`/`TopFrame2`/`TopFrame3` 完成闭环。 |
| **`d2d6598` / `ec7ee08`** | • 严格对齐 EntryNav2 `0x021E` 圆弧硬件坐标系（`0 = 3 点钟逆时针`、`0.1°` 精度），修复转角/掉头/环岛弧段方向并补充几何回归测试。<br>• 完善双语架构文档与各模块协议细节说明。 |
| **`4a1b063` / `dd0264b`** | • 引入 `0x021E` 原生圆弧、环岛底环、`DestinationMan` 风格到达实心圆标与高速变道 S 弯渲染。<br>• 新增 `docs/hud_render_showcase.png` 矢量光栅总览与实车挡风玻璃效果照片。 |
| **`7e22fad` ~ `8671c7e`** | • 初始开源核心框架（`v0.13.5`）：完成 `carplay-shim.so` 非阻塞 `0x1D01`/`0x52xx` 捕获、`hud_bridge` MHP/MOST 双缓冲实时投射、UTF-16BE 中文路名、`systemd` 临时/持久化模板与 PolyForm Noncommercial 1.0.0 许可。 |

---

## 十、原创版权声明与非商业开源许可

- **版权声明**：`Copyright (c) 2026 cerary. All rights reserved.`
- **原创性说明**：本仓库中的所有 C / C++98 源码均为作者基于实车抓包与二进制分析**独立原创编写**，不包含任何第三方源码或静态图片素材；链接所需的 `libvmostclient.so.1`、`libvmost.so.1`、`libAppFramework.A.so` 与 `libCoreFramework.A.so` 为车机原厂系统库（本仓库不提供）。
- **开源许可协议**：本项目采用 **[PolyForm Noncommercial License 1.0.0](LICENSE)** 授权：
  - ✅ **允许**：个人学习、技术研究、代码审阅、自车非商业使用与非商业二次开发（须保留原作者版权声明与完整 `LICENSE`）。
  - ❌ **严禁商用**：禁止任何个人或商业机构将本项目源码或编译产物用于**任何商业用途**（包括收费刷机/安装、硬件/软件盒子打包售卖或商业集成）。

> **喜欢这个项目的话，别忘了点一个 Star ⭐，你的支持是持续维护和适配更多车型的最大动力！**
