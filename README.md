# Tiling Seam Inspector

A JAB GameDev Tool. Right-click any image in Explorer and pick **JAB GameDev Tools ▸ Tiling Seam Inspector** to see it tiled 3 × 3, either flat or wrapped on a cube, sphere, cylinder, torus or plane. It measures the seams, fixes seams and repetition with one click, and saves the result over the original.

![Split view: original on the left, fixed result on the right](docs/split-2d.jpg)

## Quick start

1. Copy `bin/TilingSeamInspector.exe` anywhere, for example `C:\Tools\TilingSeamInspector\`. It is a single file and needs no installer and no admin rights.
2. Start it once. On the first start it asks whether to add itself to the shared **JAB GameDev Tools** right-click menu ([CONVENTION.md](third_party/jabmenu/CONVENTION.md)). You can change your answer later under **Settings ▸ Show in Explorer right-click menu**.
3. Right-click a `.png`, `.tga`, `.jpg`, `.psd`, `.tif`… On Windows 11, use *Show more options* or Shift + right-click.

```
JAB GameDev Tools  ▸  Tiling Seam Inspector  ▸  Inspect Tiling (3×3)
                                                Inspect on 3D Shape
                                                ─────────────────
                                                Make Seamless Copy
```

*Make Seamless Copy* writes `name_seamless.ext` next to the file. It uses the method and settings you last used in the app, and it never opens a window.

If you select several images and open them, they all go into one window. Use the image list at the top of the panel to switch between them.

## The window

| | |
|---|---|
| **Seam check** | **Left \| right** and **Top \| bottom** compare the step across each seam with an ordinary step between neighbouring pixels. About 1× means the seam can't be seen. **Repetition** is the share of the brightness variation that is large-scale (lighting gradients, big blotches). That variation is what makes a seamless tile still look repetitive. Each row is shown for the original and for the result. |
| **Preview** | Flat 2D, Cube, Sphere, Cylinder, Torus or Plane. Tiling runs from 1 × 1 to 8 × 8, and 3 × 3 is the default. Show *Result*, *Original* or a draggable *Split*. Hold **Space** to see the original. Orange lines mark the tile borders. In 2D, pixels stay crisp when you zoom in. |
| **Fix seams & repetition** | Three one-click fixes (below), each with its own options. Changes to the options update the result live. The **Reduce repetition ▸ Flatten shading** pre-pass works with all three. |
| **Save** | **Save over original** keeps the file's format, bit depth (8/16-bit, float HDR) and channels (gray, gray + alpha, RGB, RGBA). By default it keeps a `.bak` of the original next to it. It writes a temporary file first and then swaps it in, so a failed save never damages the original. **Save as…** writes PNG, TGA, JPEG, BMP, TIFF or HDR. **Revert** brings back the original. |

![Offset + Edge Blend on a brick texture, previewed on a cube](docs/cube-bricks.jpg)

### The fixes

| Button | What it does | Best for |
|---|---|---|
| **Offset + Edge Blend** | Offsets the image by half its size and blends the old edges away, in two separable passes (X, then Y), so the offset copy's own centre cross never shows. By default the blend follows the **best-matching seam**: a minimum-error cut through a search band, with a short feather. Turn that off for a classic gradient band whose edge is wobbled by the noise map. | Anything. With the best-match cut it suits structured textures such as bricks, tiles and planks. |
| **Histogram-Preserving Blend** | Uses the same masks, but blends with the operator from Heitz & Neyret (HPG 2018). Colours are decorrelated with PCA, each channel is mapped to a Gaussian, the values are blended with variance-preserving weights, and then mapped back through inverse look-up tables. The blend zone keeps the source's contrast and colour distribution instead of turning into a washed-out ghost. | Organic, stochastic textures: dirt, grass, rock, sand, noise. |
| **Cell Bombing + Noise** | Rebuilds the tile from a toroidal grid of jittered cells. Each cell shows a randomly placed patch of the source, optionally rotated or flipped. A tileable **noise map generated from the input** distorts the cell borders. The map is fBm mixed with the input's own high-passed luminance, so borders tend to run along cracks and gaps. Height blending favours the brighter sample at borders. The patches are blended linearly or with the histogram-preserving operator. *Randomize* 0 keeps the layout and only repairs the edges. *Randomize* 1 breaks up repetition. Use **Noise map** in the preview to look at the map, and **File ▸ Export noise map…** to save it (16-bit PNG). | Breaking up repetition in stochastic textures. |

Every method is seamless by construction, and pixels that a method doesn't touch come through bit-exact. Blending methods can't make strongly structured, misaligned patterns (bricks whose courses don't line up, text) truly periodic. For those, use Offset + Edge Blend with the best-match cut.

![Histogram-preserving result on a sphere](docs/sphere.jpg)

### Controls

| | |
|---|---|
| 2D | drag to pan, wheel to zoom at the cursor, double-click to fit |
| 3D | left-drag to orbit, right/middle-drag to pan, wheel to zoom, double-click to reset |
| Keys | **1–6** shapes · **G** tile borders · **R** auto-rotate · **F** reset camera · **Space** (hold) original |
| Files | **Ctrl+O** open · **Ctrl+S** save over original · **Ctrl+Shift+S** save as · **Ctrl+W** close · drag & drop |

## Formats

| Read | Write (and save over) |
|---|---|
| PNG (8/16-bit), JPEG, TGA, BMP, PSD (composite), GIF (first frame), HDR, PGM/PPM/PNM, plus TIFF, WebP, JPEG XR and DDS through the Windows Imaging Component | PNG (8/16-bit), JPEG (quality 95), TGA, BMP, TIFF (8/16-bit, ZIP), HDR |

Formats that can only be read (PSD, GIF, WebP, DDS, JPEG XR, PNM) can't be saved over. Use **Save as…** for those.

## Command line

```
TilingSeamInspector.exe [--view flat|cube|sphere|cylinder|torus|plane] [--new-window] [files...]
TilingSeamInspector.exe --fix offset|histogram|cellbomb|last  (--copy | --overwrite | --out <file>)
                        [--set key=value]... [--quiet] <files...>
TilingSeamInspector.exe --register   [--quiet]     add to the JAB GameDev Tools menu
TilingSeamInspector.exe --unregister [--quiet]     remove it (and the shared entry, if no other JAB tool is left)
```

`--fix` runs without a window. `--copy` writes `<name>_seamless.<ext>`, and `--overwrite` honours the *Keep backup* setting. `--set` takes any of: `flatten flatten_radius blend_width irregularity best_cut feather cells jitter randomize softness noise_amount noise_scale structure height_blend rotate flip hp_cells seed`. Example: `--fix cellbomb --set cells=6 --set flatten=0.5 --copy rock.png`.

**Uninstall:** run `TilingSeamInspector.exe --unregister`, then delete the exe. Settings live in `HKCU\Software\JAB GameDev Tools\TilingSeamInspector`.

## JAB GameDev Tools menu

The tool uses the shared `jabmenu.c` module and follows protocol 1 exactly. The ToolId is `TilingSeamInspector`, and the tool registers 16 image types (the same list as Channel Packer). The shared `jab.ico` is embedded as `RCDATA 101`. If the exe is moved, the next start re-points the menu at the new path.

**First-start question:** the convention as shipped describes only the registry protocol, not this question. The behaviour is written up as a proposed section at the end of [third_party/jabmenu/CONVENTION.md](third_party/jabmenu/CONVENTION.md), so other JAB tools can do the same. In short:

- The tool asks once, on an interactive start, if the menu entry isn't there yet.
- It records the answer in `MenuPrompted` / `InContextMenu`.
- It never asks on command-line runs.
- `--register` and `--unregister` count as an answer.
- Closing the window without answering means it asks again next time.

## Building

**Visual Studio 2019+ (x64):**
```
cmake -S . -B build -A x64
cmake --build build --config Release
```
**MinGW-w64** (Linux, WSL or MSYS2): `./build.sh` → `build/win/TilingSeamInspector.exe`. The exe is static, so there are no DLLs to ship.

It needs OpenGL 3.3, which any GPU or driver from the last decade provides.

```
src/core/     portable C++17: image I/O (stb), seam analysis, the three fixes. No Windows headers.
src/app/      Win32 + OpenGL 3.3 + Dear ImGui front end, WIC codecs, JAB menu, settings
third_party/  Dear ImGui 1.91.9, stb_image / stb_image_write, JABMenu (with its tests)
res/          app icon, jab.ico, manifest (per-monitor DPI v2, long paths), version info
tests/        tsi_cli.cpp (native test driver for the core), run_tool_tests.py (Wine), data/
```

## Tests

- **Core**, on any OS:
  ```
  g++ -O2 -std=c++17 -Ithird_party/stb tests/tsi_cli.cpp src/core/*.cpp -lpthread -o tsi_cli
  tsi_cli fix in.png out.png method=histogram
  ```
  `fix` prints the seam ratios before and after.
- **Windows build under Wine:**
  ```
  WINEPREFIX=... python3 tests/run_tool_tests.py TilingSeamInspector.exe jabtool.exe res/jab.ico
  ```
  This checks the shared menu (alone, joining and leaving another JAB tool, idempotence, the separator, the icon), the first-start state, a moved exe, headless fixes, `--overwrite` with `.bak`, 16-bit gray PNG and RGBA TGA round trips, TIFF through WIC, and bad input. JABMenu's own `third_party/jabmenu/test/run_wine_tests.py` also passes unchanged.

## Third-party

Dear ImGui (MIT), stb_image / stb_image_write (public domain / MIT), Roboto Medium (Apache 2.0), used as a fallback when Segoe UI isn't installed. Their licence files are in `third_party/` (`imgui/LICENSE.txt`, `stb/LICENSE`, `fonts/NOTICE-Roboto.txt`).
