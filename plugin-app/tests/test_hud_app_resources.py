#!/usr/bin/env python3
"""Offline resource & install/uninstall acceptance tests for CarPlayHudApp."""
import os
import struct
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "toolchain"))
from hud_app_resources import LANGS, generate  # noqa: E402


def test_resources():
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        generate(out)

        # 1. Manifest checks (unique connector id 213)
        man = ET.fromstring((out / "CarPlayHudApp.manifest").read_bytes())
        assert man.findtext("name") == "CarPlayHudApp"
        assert man.findtext("file") == "{pluginDir}/CarPlayHudApp"
        assert man.findtext("config/dependencies/pluginAppConnector/id") == "213"

        # 2. XML coexistence IDs & unique IDs
        root = ET.fromstring((out / "CarPlayHudApp.xml").read_bytes())
        app = root.find("pluginApp")
        assert app is not None
        assert app.attrib["applicationType"] == "OnlineServices"
        assert app.attrib["entryButtonFocusID"] == "32754"
        assert app.attrib["applicationWeight"] == "215"

        action_ids = [el.attrib["id"] for el in app.findall("actions/*")]
        assert len(action_ids) == len(set(action_ids)), "duplicate action IDs"

        model_ids = [el.attrib["id"] for el in app.findall("models/*")]
        assert len(model_ids) == len(set(model_ids)), "duplicate model IDs"

        state_ids = [el.attrib["id"] for el in app.findall("hmiStates/hmiState")]
        assert len(state_ids) == len(set(state_ids)), "duplicate state IDs"

        comp_ids = [el.attrib["id"] for el in app.findall(".//components/*")]
        assert len(comp_ids) == len(set(comp_ids)), "duplicate component IDs"

        # Every referenced action/model/state exists, and every raAction is bound 1:1 to a single component
        action_set = set(action_ids)
        ra_action_set = {el.attrib["id"] for el in app.findall("actions/raAction")}
        ra_action_refs = []
        model_set = set(model_ids)
        state_set = set(state_ids)
        for el in app.findall(".//components/*"):
            if "action" in el.attrib:
                aid = el.attrib["action"]
                assert aid in action_set, f"missing action {aid}"
                if aid in ra_action_set:
                    ra_action_refs.append(aid)
            if "model" in el.attrib:
                assert el.attrib["model"] in model_set, f"missing model {el.attrib['model']}"
            if "textModel" in el.attrib:
                assert el.attrib["textModel"] in model_set, f"missing textModel {el.attrib['textModel']}"
        assert len(ra_action_refs) == len(set(ra_action_refs)), "raAction must be bound 1:1 (no cross-state reuse)"
        assert set(ra_action_refs) == ra_action_set, "every declared raAction must be bound to a component"
        for act in app.findall("actions/hmiAction"):
            assert act.attrib["target"] in state_set

        # 3. Images.zip contains valid 63x54 PNG at 57001.png
        with zipfile.ZipFile(out / "CarPlayHudApp_ALL_Images.zip") as z:
            assert z.namelist() == ["57001.png"]
            png = z.read("57001.png")
            assert png[:8] == b"\x89PNG\r\n\x1a\n"
            w, h = struct.unpack_from(">II", png, 16)
            assert (w, h) == (63, 54), f"unexpected icon size {(w, h)}"

        # Verify deprecated actions/models are removed in v0.15.2/v0.15.3
        assert "202" not in action_set and "215" not in action_set
        assert "222" not in action_set and "224" not in action_set
        assert "315" not in model_set and "324" not in model_set
        assert "415" not in model_set and "422" not in model_set and "424" not in model_set

        # Verify State 10 ends with status (109) + Built By TAO credit (110) and has no preview button (102)
        st10_ids = [el.attrib["id"] for el in app.findall("hmiStates/hmiState[@id='10']/components/*")]
        assert "102" not in st10_ids and st10_ids[-2:] == ["109", "110"], st10_ids

        # Verify State 14 places credit (149) right after CarPlay counter (144) and before separator (145)
        st14_ids = [el.attrib["id"] for el in app.findall("hmiStates/hmiState[@id='14']/components/*")]
        assert st14_ids == ["141", "142", "143", "144", "149", "145", "146", "147", "148"], st14_ids

        # 4. Texts.zip contains all locales and all textIds referenced in XML + C++ ranges
        referenced_tids = {int(el.attrib["textId"]) for el in app.findall("models/textIdModel")}
        for c in (2, 3, 4, 5, 6, 7, 8, 11):
            referenced_tids.add(100 + c)
            referenced_tids.add(140 + c)
        referenced_tids.add(140)
        with zipfile.ZipFile(out / "CarPlayHudApp_ALL_Texts.zip") as z:
            names = set(z.namelist())
            for lang in LANGS:
                fname = f"{lang}.txt"
                assert fname in names, f"missing locale {fname}"
                rows = {}
                for line in z.read(fname).decode("utf-8").splitlines():
                    k, v = line.split("=", 1)
                    rows[int(k)] = v
                assert 100000 in rows
                assert rows[24] == "Built By TAO"
                assert rows[71] == "Built By TAO · Github.com/cerary"
                for c in (2, 3, 4, 11):
                    assert "0x" not in rows[100 + c], rows[100 + c]
                    assert "0x" not in rows[140 + c], rows[140 + c]
                missing = referenced_tids - set(rows.keys())
                assert not missing, f"{fname} missing textIds: {missing}"


def test_install_uninstall_fake_root():
    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = Path(tmp)
        fake_root = tmp_path / "root"
        (fake_root / "opt/hmi/lib").mkdir(parents=True)
        (fake_root / "var/local/data/CarPlayHudApp").mkdir(parents=True)
        (fake_root / "var/local/data/CarPlayHudApp/app-guard").write_text("3\n")
        (fake_root / "var/local/data/CarPlayHudApp/hud.conf").write_text("primary_color=6\n")

        pkg = tmp_path / "CarPlayHudApp"
        generate(pkg)
        (pkg / "libCarPlayHudApp.so").write_bytes(b"\x7fELFdummy-so-bytes")
        files_list = sorted(p.name for p in pkg.iterdir())
        (pkg / "FILES").write_text("".join(f"{(pkg / n).stat().st_size} {n}\n" for n in files_list))
        for script in ("install.sh", "uninstall.sh"):
            dst = pkg / script
            dst.write_bytes((ROOT / "package" / script).read_bytes())
            dst.chmod(0o755)

        env = {**os.environ, "CHUD_ROOT": str(fake_root)}
        subprocess.run(["sh", str(pkg / "install.sh")], check=True, env=env)
        dest = fake_root / "opt/hmi/data/ro/Plugins/CarPlayHudApp"
        for n in files_list:
            assert (dest / n).exists(), f"missing installed {n}"
        assert (dest / "libCarPlayHudApp.so").stat().st_mode & 0o111
        assert not (fake_root / "var/local/data/CarPlayHudApp/app-guard").exists()
        assert (fake_root / "var/local/data/CarPlayHudApp/hud.conf").exists()

        # Uninstall preserves hud.conf unless --purge
        subprocess.run(["sh", str(pkg / "uninstall.sh")], check=True, env=env)
        assert not dest.exists()
        assert (fake_root / "var/local/data/CarPlayHudApp/hud.conf").exists()

        # Reinstall then uninstall --purge removes data dir too
        subprocess.run(["sh", str(pkg / "install.sh")], check=True, env=env)
        subprocess.run(["sh", str(pkg / "uninstall.sh"), "--purge"], check=True, env=env)
        assert not dest.exists()
        assert not (fake_root / "var/local/data/CarPlayHudApp").exists()


if __name__ == "__main__":
    test_resources()
    test_install_uninstall_fake_root()
    print("ALL test_hud_app_resources ASSERTIONS PASSED!")
