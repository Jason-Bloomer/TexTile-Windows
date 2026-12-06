#!/usr/bin/env python3
"""Wine tests for Tiling Seam Inspector: the shared JAB menu, the first-run state, headless fixes
and WIC (TIFF) round trips.

    WINEPREFIX=... python3 run_tool_tests.py <TilingSeamInspector.exe> <jabtool.exe> <jab.ico>

Needs wine64, Pillow and numpy. jabtool.exe is JABMenu's test driver (third_party/jabmenu/test).
"""
import os, shutil, subprocess, sys, tempfile
import numpy as np
from PIL import Image

WINE = os.environ.get("WINE", "/usr/lib/wine/wine64")
PREFIX = os.environ["WINEPREFIX"]
C = "HKEY_CURRENT_USER\\Software\\Classes"
ICON = os.path.join(PREFIX, "drive_c/users", os.environ.get("WINEUSER", "root"), "AppData/Local/JAB GameDev Tools/jab.ico")
SETTINGS = "HKCU\\Software\\JAB GameDev Tools\\TilingSeamInspector"
TARGETS = [".png", ".tga", ".jpg", ".jpeg", ".bmp", ".psd", ".gif", ".hdr", ".dds", ".tif", ".tiff", ".pgm", ".ppm", ".pnm", ".webp", ".jxr"]
FAILS = []


def run(*args, check=True):
    p = subprocess.run([WINE, *args], capture_output=True, text=True, errors="replace")
    if check and p.returncode not in (0, 1):
        raise RuntimeError(f"{args}: rc={p.returncode} {p.stdout} {p.stderr}")
    return p


def wait():
    subprocess.run(["wineserver", "-w"], env=os.environ)


def winpath(p):
    return "Z:" + os.path.abspath(p).replace("/", "\\")


def classes():
    wait()
    with tempfile.TemporaryDirectory() as d:
        out = os.path.join(d, "c.reg")
        run("reg", "export", "HKCU\\Software\\Classes", winpath(out), "/y")
        raw = open(out, "rb").read()
    text = raw.decode("utf-16") if raw[:2] in (b"\xff\xfe", b"\xfe\xff") else raw.decode("utf-8", "replace")
    keys, cur = {}, None
    for line in text.splitlines():
        if line.startswith("[") and line.endswith("]"):
            path = line[1:-1]
            rel = path[len(C):].lstrip("\\") if path.startswith(C) else path
            cur = keys.setdefault(rel.lower(), {})
        elif cur is not None and "=" in line:
            name, val = line.split("=", 1)
            name = "" if name == "@" else name.strip('"')
            if val.startswith('"'):
                val = val[1:-1].replace('\\\\', '\\').replace('\\"', '"')
            elif val.startswith("dword:"):
                val = int(val[6:], 16)
            cur[name] = val
    return keys


def setting(name):
    p = run("reg", "query", SETTINGS, "/v", name, check=False)
    for line in p.stdout.splitlines():
        parts = line.split()
        if parts and parts[0] == name:
            v = parts[-1]
            return int(v, 16) if v.startswith("0x") else v
    return None


def check(name, cond, detail=""):
    print(("  PASS  " if cond else "  FAIL  ") + name + ("" if cond else f"   {detail}"))
    if not cond:
        FAILS.append(name)


def parent(k, target):
    base = f"systemfileassociations\\{target}" if target.startswith(".") else target
    return k.get(f"{base}\\shell\\jab.gamedevtools".lower())


def menu_tools(k, slug):
    pre = f"jab.gamedevtools\\menus\\{slug}\\shell\\".lower()
    return sorted(p[len(pre):] for p in k if p.startswith(pre) and "\\" not in p[len(pre):])


def clean():
    for key in ["JAB.GameDevTools"]:
        run("reg", "delete", f"HKCU\\Software\\Classes\\{key}", "/f", check=False)
    for t in TARGETS + [".fbx"]:
        run("reg", "delete", f"HKCU\\Software\\Classes\\SystemFileAssociations\\{t}", "/f", check=False)
    run("reg", "delete", SETTINGS, "/f", check=False)
    if os.path.exists(ICON):
        os.remove(ICON)


def seams(path):
    """(left/right, top/bottom) seam step relative to the interior step, like the tool's own check."""
    a = np.asarray(Image.open(path).convert("RGB"), np.float32).mean(axis=2)
    sx = np.abs(a[:, -1] - a[:, 0]).mean() / max(1e-4, np.abs(np.diff(a[:, :9], axis=1)).mean())
    sy = np.abs(a[-1, :] - a[0, :]).mean() / max(1e-4, np.abs(np.diff(a[:9, :], axis=0)).mean())
    return sx, sy


TSI, JABTOOL, JABICO = sys.argv[1], sys.argv[2], sys.argv[3]
os.environ["JABICO"] = winpath(JABICO)
work = tempfile.mkdtemp(prefix="tsi_")

print("== --register creates the shared parent and the tool's submenu")
clean()
r = run(TSI, "--register", "--quiet")
check("register exit code 0", r.returncode == 0, r.stdout + r.stderr)
k = classes()
check("parent on every image type", all(parent(k, t) is not None for t in TARGETS), [t for t in TARGETS if parent(k, t) is None])
p = parent(k, ".png") or {}
check("parent label", p.get("MUIVerb") == "JAB GameDev Tools", p)
check("parent points at the png menu", p.get("ExtendedSubCommandsKey") == "JAB.GameDevTools\\Menus\\png", p)
check("parent icon is the shared jab.ico", p.get("Icon", "").endswith("\\JAB GameDev Tools\\jab.ico"), p)
check("shared icon written from the embedded resource",
      os.path.exists(ICON) and open(ICON, "rb").read() == open(JABICO, "rb").read())
t = k.get("jab.gamedevtools\\menus\\psd\\shell\\tilingseaminspector", {})
check("tool submenu", t.get("MUIVerb") == "Tiling Seam Inspector" and t.get("ExtendedSubCommandsKey") == "JAB.GameDevTools\\Tools\\TilingSeamInspector", t)
check("tool icon is its exe", t.get("Icon", "").lower().endswith("tilingseaminspector.exe,0"), t)
items = sorted(p.split("\\")[-1] for p in k if p.startswith("jab.gamedevtools\\tools\\tilingseaminspector\\shell\\") and p.count("\\") == 4)
check("three commands in order", items == ["01_open", "02_open3d", "03_copy"], items)
base = "jab.gamedevtools\\tools\\tilingseaminspector\\shell\\"
check("labels", [k.get(base + i, {}).get("MUIVerb") for i in items] == ["Inspect Tiling (3\u00d73)", "Inspect on 3D Shape", "Make Seamless Copy"],
      [k.get(base + i, {}).get("MUIVerb") for i in items])
cmd = lambda i: k.get(base + i + "\\command", {}).get("", "")
check("open command", cmd("01_open").lower().endswith('tilingseaminspector.exe" "%1"'), cmd("01_open"))
check("3D command", cmd("02_open3d").lower().endswith('tilingseaminspector.exe" --view sphere "%1"'), cmd("02_open3d"))
check("copy command", cmd("03_copy").lower().endswith('tilingseaminspector.exe" --fix last --copy "%1"'), cmd("03_copy"))
check("separator above the copy command", k.get(base + "03_copy", {}).get("CommandFlags") == 0x20)
check("first-run state recorded", setting("MenuPrompted") == 1 and setting("InContextMenu") == 1, (setting("MenuPrompted"), setting("InContextMenu")))

print("== registering twice changes nothing")
before = classes()
run(TSI, "--register", "--quiet")
check("registry unchanged", classes() == before)

print("== joins another JAB tool's parent, leaves it intact on removal")
clean()
run(JABTOOL, "reg", "ToolB", "Tool B", "C:\\Tools\\ToolB.exe", "1", ".png", ".fbx")
run(TSI, "--register", "--quiet")
k = classes()
check("one shared .png parent with both tools", menu_tools(k, "png") == ["tilingseaminspector", "toolb"], menu_tools(k, "png"))
check("ToolB's .fbx untouched", menu_tools(k, "fbx") == ["toolb"], menu_tools(k, "fbx"))
run(TSI, "--unregister", "--quiet")
k = classes()
check("after removal: ToolB keeps the .png parent", parent(k, ".png") is not None and menu_tools(k, "png") == ["toolb"], menu_tools(k, "png"))
check("after removal: .tga parent gone", parent(k, ".tga") is None)
check("after removal: shared icon kept for ToolB", os.path.exists(ICON))
check("InContextMenu cleared", setting("InContextMenu") == 0, setting("InContextMenu"))
run(JABTOOL, "unreg", "ToolB")
k = classes()
check("both gone: nothing left", not any(p.startswith("jab.gamedevtools") for p in k) and not os.path.exists(ICON))

print("== the GUI's first start asks, and does not register by itself")
clean()
shot = os.path.join(work, "first.png")
img = os.path.join(work, "stones.png")
shutil.copy(os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "stones.png"), img)
run(TSI, "--new-window", "--capture", winpath(shot), "--capture-frame", "6", "--capture-exit", winpath(img))
check("GUI started and captured a frame", os.path.exists(shot))
check("not registered without an answer", parent(classes(), ".png") is None)
check("question still pending (no MenuPrompted yet)", setting("MenuPrompted") is None, setting("MenuPrompted"))

print("== a moved exe re-points the menu on start")
clean()
moved_dir = os.path.join(work, "moved")
os.makedirs(moved_dir)
moved = os.path.join(moved_dir, "TilingSeamInspector.exe")
shutil.copy(TSI, moved)
run(TSI, "--register", "--quiet")
run(moved, "--new-window", "--capture", winpath(os.path.join(work, "moved.png")), "--capture-frame", "4", "--capture-exit")
k = classes()
c = k.get(base + "01_open\\command", {}).get("", "")
check("command now runs the moved exe", "\\moved\\tilingseaminspector.exe" in c.lower(), c)
run(TSI, "--unregister", "--quiet")

print("== headless fixes")
src = os.path.join(work, "stones.png")
for m in ["offset", "histogram", "cellbomb"]:
    out = os.path.join(work, f"out_{m}.png")
    r = run(TSI, "--fix", m, "--out", winpath(out), "--quiet", winpath(src))
    ok = r.returncode == 0 and os.path.exists(out)
    sx, sy = seams(out) if ok else (99, 99)
    check(f"{m}: output written and seamless ({sx:.2f}, {sy:.2f})", ok and sx < 1.6 and sy < 1.6)
r = run(TSI, "--fix", "histogram", "--copy", "--quiet", winpath(src))
check("--copy writes <name>_seamless.png", os.path.exists(os.path.join(work, "stones_seamless.png")))
ov = os.path.join(work, "over.png")
shutil.copy(src, ov)
orig_bytes = open(ov, "rb").read()
r = run(TSI, "--fix", "offset", "--overwrite", "--quiet", winpath(ov))
check("--overwrite replaced the file", r.returncode == 0 and open(ov, "rb").read() != orig_bytes)
check("--overwrite kept a .bak with the original bytes", os.path.exists(ov + ".bak") and open(ov + ".bak", "rb").read() == orig_bytes)
check("no temp files left", not [f for f in os.listdir(work) if ".tsi-tmp." in f])
run("reg", "add", SETTINGS, "/v", "LastParams", "/t", "REG_SZ", "/d", "method=cellbomb;cells=6;seed=7", "/f")
r = run(TSI, "--fix", "last", "--out", winpath(os.path.join(work, "last.png")), "--quiet", winpath(src))
check("--fix last uses the saved settings", r.returncode == 0 and os.path.exists(os.path.join(work, "last.png")))

print("== formats keep their depth and channels")
a16 = (np.linspace(0, 65535, 300 * 200).reshape(200, 300) * 0.5 + np.random.default_rng(1).integers(0, 30000, (200, 300))).astype(np.uint16)
Image.fromarray(a16).save(os.path.join(work, "g16.png"))
run(TSI, "--fix", "offset", "--copy", "--quiet", winpath(os.path.join(work, "g16.png")))
im = Image.open(os.path.join(work, "g16_seamless.png"))
check("16-bit gray PNG stays 16-bit gray", im.mode in ("I;16", "I") and im.size == (300, 200), (im.mode, im.size))
rgba = np.dstack([np.random.default_rng(2).integers(0, 255, (128, 128, 3)), np.full((128, 128), 77)]).astype(np.uint8)
Image.fromarray(rgba, "RGBA").save(os.path.join(work, "a.tga"))
run(TSI, "--fix", "offset", "--copy", "--quiet", winpath(os.path.join(work, "a.tga")))
im = Image.open(os.path.join(work, "a_seamless.tga"))
check("RGBA TGA stays RGBA with its alpha", im.mode == "RGBA" and np.asarray(im)[..., 3].mean() == 77, im.mode)

print("== TIFF through WIC")
tif = os.path.join(work, "t.tif")
Image.open(src).save(tif)
r = run(TSI, "--fix", "histogram", "--copy", "--quiet", winpath(tif))
out = os.path.join(work, "t_seamless.tif")
ok = r.returncode == 0 and os.path.exists(out)
check("TIFF read and written", ok, r.stderr)
if ok:
    im = Image.open(out)
    sx, sy = seams(out)
    check(f"TIFF result readable, same size, seamless ({sx:.2f}, {sy:.2f})", im.size == (512, 512) and sx < 1.6 and sy < 1.6, (im.size, im.mode))

print("== unreadable input fails cleanly")
bad = os.path.join(work, "bad.png")
open(bad, "wb").write(b"not an image")
r = run(TSI, "--fix", "offset", "--copy", "--quiet", winpath(bad))
check("non-zero exit code, no output", r.returncode != 0 and not os.path.exists(os.path.join(work, "bad_seamless.png")))

clean()
shutil.rmtree(work, ignore_errors=True)
print()
print("FAILED: " + ", ".join(FAILS) if FAILS else "All Tiling Seam Inspector tests passed.")
sys.exit(1 if FAILS else 0)
