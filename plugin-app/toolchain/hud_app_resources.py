#!/usr/bin/env python3
"""Generate EntryNav2 RHMI resources for CarPlayHudApp (XML, manifest, Texts.zip, Images.zip)."""
import argparse
from pathlib import Path
import sys
import xml.etree.ElementTree as ET
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "res"))
from make_icon import build_icon  # noqa: E402

LANGS = {
    "de": "Deutsch",
    "en-UK": "English (UK)",
    "en-US": "English (US)",
    "es-ES": "Espanol",
    "es-US": "Espanol (US)",
    "fr-FR": "Francais",
    "fr-CA": "Francais (CA)",
    "it": "Italiano",
    "pt": "Portugues",
    "ru": "Russian",
    "pl": "Polski",
    "zh-CN": "Chinese (Simplified)",
    "zh-cn": "Chinese (Simplified)",
    "zh-TW": "Chinese (Traditional)",
}

PRI_COLOR_NAMES = {
    2: "0x02 浅灰白",
    3: "0x03 暗灰",
    4: "0x04 经典纯白",
    5: "0x05 调色位5",
    6: "0x06 原厂引导色",
    7: "0x07 调色位7",
    8: "0x08 调色位8",
    9: "0x09 警示色1",
    10: "0x0A 透明/抠图",
    11: "0x0B 警示色2",
}

DIM_COLOR_NAMES = {
    0: "隐藏辅路与暗车道",
    2: "0x02 浅灰白",
    3: "0x03 经典暗灰",
    4: "0x04 纯白",
    5: "0x05 调色位5",
    6: "0x06 原厂引导色",
    7: "0x07 调色位7",
    8: "0x08 调色位8",
    9: "0x09 警示色1",
    10: "0x0A 透明",
    11: "0x0B 警示色2",
}


def strings() -> dict:
    s = {
        1: "CarPlay HUD",
        10: "CarPlay HUD 投屏",
        11: "风挡预览（5 秒）",
        12: "风挡预览中…（点此停止）",
        13: "显示内容",
        14: "显示颜色",
        15: "显示布局",
        16: "运行状态与维护",
        20: "状态：桥接服务在线",
        21: "状态：桥接服务未运行",
        22: "状态：已关闭投屏",
        23: "状态：原厂预警让屏中",
        30: "多车道引导",
        31: "道路名称",
        32: "距离与单位",
        33: "原厂预警 / 导航避让",
        34: "路名仅用 ASCII（排障）",
        40: "圆弧同色兼容（>4色防色差）",
        41: "提示：路名与距离由风挡硬件自动日白夜橙",
        50: "复合大图（顶部车道 + 下方箭头）",
        51: "原厂分栏（独立车道条 + 满高箭头）",
        52: "极简大箭头（仅转向箭头 + 距离）",
        60: "桥接状态：在线（HUD 会话活跃）",
        61: "桥接状态：在线（等待 CarPlay 导航）",
        62: "桥接状态：未运行（检查 hud-bridge）",
        63: "避让状态：原厂预警/导航让屏中",
        64: "避让状态：已就绪（apnl6 已接入）",
        65: "避让状态：待命（纯 CarPlay 模式）",
        66: "避让状态：已关闭避让",
        67: "刷新运行状态",
        68: "重置 HUD 会话",
        69: "恢复默认设置",
        70: "CarPlay HUD 设置 v0.15.1 · EntryNav2",
    }
    for idx, label in PRI_COLOR_NAMES.items():
        s[100 + idx] = f"主箭头配色：{label}"
        s[120 + idx] = f"调色板步进试测：0x{idx:02X}（点此+1）"
    for idx, label in DIM_COLOR_NAMES.items():
        s[140 + idx] = f"辅路 / 暗车道：{label}"
    return s


def node(parent, tag, **attrs):
    return ET.SubElement(parent, tag, {k: str(v) for k, v in attrs.items()})


def build_manifest() -> bytes:
    return (
        '<?xml version="1.0" encoding="utf-8"?>\n'
        "<plugin>\n"
        "\t<name>CarPlayHudApp</name>\n"
        "\t<type>App</type>\n"
        "\t<file>{pluginDir}/CarPlayHudApp</file>\n"
        "\t<config>\n"
        "\t\t<autoStart>yes</autoStart>\n"
        "\t\t<dependencies>\n"
        "\t\t\t<pluginAppConnector>\n"
        "\t\t\t\t<type>Etch</type>\n"
        "\t\t\t\t<id>213</id>\n"
        "\t\t\t\t<asyncCallbacks>yes</asyncCallbacks>\n"
        "\t\t\t</pluginAppConnector>\n"
        "\t\t</dependencies>\n"
        "\t\t<parameters>\n"
        "\t\t\t<DescFile>{pluginDir}/CarPlayHudApp.xml</DescFile>\n"
        "\t\t\t<TextDBFile>{pluginDir}/CarPlayHudApp_ALL_Texts.zip</TextDBFile>\n"
        "\t\t\t<ImageDBFile>{pluginDir}/CarPlayHudApp_ALL_Images.zip</ImageDBFile>\n"
        "\t\t</parameters>\n"
        "\t</config>\n"
        "</plugin>\n"
    ).encode("utf-8")


def build_xml() -> bytes:
    txt = strings()
    root = ET.Element("pluginApps")
    app = node(
        root,
        "pluginApp",
        applicationType="OnlineServices",
        applicationWeight=215,
        entryButtonFocusID=32754,
        insertAfterFocusID=2270,
        insertStateID=20,
        text=txt[1],
    )
    node(app, "comment")
    node(
        node(app, "entryButton", action=100, id=1, model=400, imageModel=4, previewModel=22),
        "properties",
    )

    actions = node(app, "actions")
    # Navigation HMI actions (instant native page switching)
    for aid, target in [(100, 10), (111, 11), (112, 12), (113, 13), (114, 14)]:
        node(actions, "hmiAction", id=aid, target=target)
    # Interactive RA actions handled in libCarPlayHudApp.so (strict 1:1 per component)
    for aid in [
        201, 202,
        211, 212, 213, 214, 215, 216,
        221, 222, 223, 224, 226,
        231, 232, 233, 236,
        241, 242, 243,
    ]:
        node(actions, "raAction", id=aid)

    models = node(app, "models")
    node(models, "imageIdModel", id=4, imageId=57001)
    node(models, "raPreviewModel", id=22, modelType="StatePreview", previewState=10)

    # Boolean models for checkboxes
    for mid in [301, 311, 312, 313, 314, 315, 324, 331, 332, 333]:
        node(models, "raBoolModel", id=mid)

    # TextID models (UTF-8 Chinese via TextDB)
    text_models = [
        (400, 1),
        (401, 10),
        (402, 11),
        (403, 13),
        (404, 14),
        (405, 15),
        (406, 16),
        (407, 21),
        (411, 30),
        (412, 31),
        (413, 32),
        (414, 33),
        (415, 34),
        (421, 104),
        (422, 124),
        (423, 143),
        (424, 40),
        (425, 41),
        (431, 50),
        (432, 51),
        (433, 52),
        (441, 62),
        (442, 65),
        (443, 67),
        (444, 68),
        (445, 69),
        (446, 70),
    ]
    for mid, tid in text_models:
        node(node(models, "textIdModel", id=mid, textId=tid), "synonyms")

    # Live ASCII telemetry models on status page
    node(models, "raDataModel", id=501)
    node(models, "raDataModel", id=502)

    events = node(app, "events")
    node(events, "focusEvent", id=90, target=10)

    states = node(app, "hmiStates")

    # State 10: Main Page
    st_main = node(states, "hmiState", id=10, text=txt[1], textModel=400)
    c_main = node(st_main, "components")
    node(c_main, "checkbox", action=201, id=101, model=301, text=txt[10], textModel=401)
    node(c_main, "button", action=202, id=102, model=402, text=txt[11])
    node(c_main, "separator", id=103)
    node(c_main, "button", action=111, id=104, model=403, text=txt[13])
    node(c_main, "button", action=112, id=105, model=404, text=txt[14])
    node(c_main, "button", action=113, id=106, model=405, text=txt[15])
    node(c_main, "separator", id=107)
    node(c_main, "button", action=114, id=108, model=406, text=txt[16])
    node(c_main, "label", id=109, model=407)

    # State 11: Display Content
    st_content = node(states, "hmiState", id=11, parentId=10, text=txt[13], textModel=403)
    c_content = node(st_content, "components")
    node(c_content, "checkbox", action=211, id=111, model=311, text=txt[30], textModel=411)
    node(c_content, "checkbox", action=212, id=112, model=312, text=txt[31], textModel=412)
    node(c_content, "checkbox", action=213, id=113, model=313, text=txt[32], textModel=413)
    node(c_content, "checkbox", action=214, id=114, model=314, text=txt[33], textModel=414)
    node(c_content, "separator", id=115)
    node(c_content, "checkbox", action=215, id=116, model=315, text=txt[34], textModel=415)
    node(c_content, "button", action=216, id=117, model=402, text=txt[11])

    # State 12: Colors
    st_colors = node(states, "hmiState", id=12, parentId=10, text=txt[14], textModel=404)
    c_colors = node(st_colors, "components")
    node(c_colors, "button", action=221, id=121, model=421, text=txt[104])
    node(c_colors, "button", action=222, id=122, model=422, text=txt[124])
    node(c_colors, "button", action=223, id=123, model=423, text=txt[143])
    node(c_colors, "checkbox", action=224, id=124, model=324, text=txt[40], textModel=424)
    node(c_colors, "separator", id=125)
    node(c_colors, "button", action=226, id=126, model=402, text=txt[11])
    node(c_colors, "label", id=127, model=425)

    # State 13: Layout Mode
    st_layout = node(states, "hmiState", id=13, parentId=10, text=txt[15], textModel=405)
    c_layout = node(st_layout, "components")
    node(c_layout, "checkbox", action=231, id=131, model=331, text=txt[50], textModel=431)
    node(c_layout, "checkbox", action=232, id=132, model=332, text=txt[51], textModel=432)
    node(c_layout, "checkbox", action=233, id=133, model=333, text=txt[52], textModel=433)
    node(c_layout, "separator", id=134)
    node(c_layout, "button", action=236, id=135, model=402, text=txt[11])

    # State 14: Status & Maintenance
    st_status = node(states, "hmiState", id=14, parentId=10, text=txt[16], textModel=406)
    c_status = node(st_status, "components")
    node(c_status, "label", id=141, model=441)
    node(c_status, "label", id=142, model=442)
    node(c_status, "label", id=143, model=501, text="HUD: --")
    node(c_status, "label", id=144, model=502, text="RGD: --")
    node(c_status, "separator", id=145)
    node(c_status, "button", action=241, id=146, model=443, text=txt[67])
    node(c_status, "button", action=242, id=147, model=444, text=txt[68])
    node(c_status, "button", action=243, id=148, model=445, text=txt[69])
    node(c_status, "label", id=149, model=446)

    ET.indent(root, space="  ")
    return ET.tostring(root, encoding="utf-8", xml_declaration=True) + b"\n"


def write_zip(path: Path, members: dict) -> None:
    with zipfile.ZipFile(path, "w") as z:
        for name in sorted(members.keys()):
            info = zipfile.ZipInfo(name)
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            z.writestr(info, members[name], compress_type=zipfile.ZIP_DEFLATED)


def generate(out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    icon_path = ROOT / "res" / "row_icon_63x54.png"
    if not icon_path.exists():
        build_icon(icon_path)

    (out_dir / "CarPlayHudApp.manifest").write_bytes(build_manifest())
    (out_dir / "CarPlayHudApp.xml").write_bytes(build_xml())
    write_zip(out_dir / "CarPlayHudApp_ALL_Images.zip", {"57001.png": icon_path.read_bytes()})

    base_strings = strings()
    text_files = {}
    for lang, name in LANGS.items():
        rows = {100000: name, **base_strings}
        text_files[f"{lang}.txt"] = "".join(f"{k}={v}\n" for k, v in sorted(rows.items())).encode("utf-8")
    write_zip(out_dir / "CarPlayHudApp_ALL_Texts.zip", text_files)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    generate(parser.parse_args().output)
