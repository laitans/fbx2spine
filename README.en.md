# FBX2Spine

**English** | [简体中文](README.md)

**A Windows desktop tool that converts FBX 3D character animation into Spine 4.1 skeletal animation assets (`.json` + `.atlas` + `.png`), with a CLI, a GUI and an offline preview player.**

Feed it an `.fbx` containing a skinned mesh and animation (typically a [Mixamo](https://www.mixamo.com/) character), pick a camera angle, and FBX2Spine will:

- project the 3D skeleton into Spine bones and generate per-bone keyframed animation;
- convert the model mesh into Spine **weighted mesh attachments**, with textures packed into an atlas;
- work out the per-frame depth order of triangles to reproduce 3D front/back occlusion as faithfully as possible;
- write all three output files in one go, loadable directly by any **Spine 4.1 runtime** (WeChat Mini Games, Cocos Creator, web, native, …) with no extra work in the Spine editor.

> Current version **v3.1.0**. **Windows x64** only.

---

## Contents

- [Features](#features)
- [How It Works](#how-it-works)
- [Requirements](#requirements)
- [Build from Source](#build-from-source)
- [Publish a Release (CI build on tag)](#publish-a-release-ci-build-on-tag)
- [Quick Start (CLI)](#quick-start-cli)
- [CLI Reference](#cli-reference)
- [GUI](#gui)
- [Previewing Exported Files (Spine Player)](#previewing-exported-files-spine-player)
- [Using the Exported Assets at Runtime](#using-the-exported-assets-at-runtime)
- [Project Layout](#project-layout)
- [Known Limitations](#known-limitations)
- [Third-Party Libraries and Licenses](#third-party-libraries-and-licenses)
- [Documentation](#documentation)

---

## Features

| Area | Details |
|------|---------|
| Input | FBX files with a skinned mesh + skeletal animation (tested mainly with Mixamo characters) |
| Skeleton | 3D → 2D bone projection producing a Spine bone hierarchy; optional Mixamo bone-name mapping (`mapping/mixamo_mapping.txt`) |
| Mesh | Spine weighted mesh attachments; vertices follow the bones through linear blend skinning (LBS) |
| Textures | Textures are extracted from the FBX and packed into an atlas PNG, with an optional maximum texture size (default 2048) |
| Camera | Front / back / left / right / three-quarter presets or arbitrary yaw / pitch; orthographic (CLI default) or perspective projection; X / Y flip |
| Depth | Back-face culling, plus depth-based segmentation into multiple attachments switched through attachment / drawOrder timelines, to reduce front/back occlusion errors (colour blocks) while rotating |
| File size | Keyframe simplification, root-motion removal, and deform tracks off by default (roughly an order of magnitude smaller) |
| Multiple animations | List every animation in the FBX and choose which one to export |
| Usability | CLI (batch scripting), GUI (live 3D preview + tuning), offline Spine player; non-ASCII (e.g. Chinese) paths supported |
| Output | Spine **4.1** JSON + Atlas + PNG, three files sharing one base name |

## How It Works

```
FBX file
  │
  ├─ Skeleton ──► axis/unit normalization ──► 2D projection ──► keyframe simplification ──► Spine bones + animation tracks
  │
  └─ Mesh ──► per-frame LBS skinning ──► 2D projection ──► triangle depth sorting / back-face culling
                                                     │
                                                     ├─ split by depth into several "segment attachments"
                                                     └─ attachment + drawOrder timelines (switch segments, reorder slots)
  │
  └─ Textures ──► extract / resize ──► pack atlas ──► PNG + Atlas
                                                        │
                                        <name>.json + <name>.atlas + <name>.png
```

Key design points:

- **Skeletal animation**: the world transforms of the 3D bones are projected onto the screen plane and written as offsets from the setup pose (`translate` / `rotate` / `scale`), then simplified with a Douglas-Peucker-style threshold.
- **Mesh attachments**: each body part (head, torso, limbs, …) becomes a Spine mesh attachment whose vertex weights come straight from the FBX skinning, so limbs follow the bones.
- **Depth segmentation**: a 2D runtime has no real Z-buffer; the front/back relationship of triangles is expressed through slot order. The tool computes the triangle depth order for every frame, splits frame ranges whose order differs significantly into separate attachments (`_s0`, `_s1`, …), and switches between them at runtime through an attachment timeline. A higher `--max-depth-segments` gives more accurate occlusion and a bigger file.
- **Root-motion removal**: the root bone's linear displacement is removed by default so the character plays in place.

## Requirements

| Item | Requirement |
|------|-------------|
| OS | Windows 10 / 11 x64 |
| Compiler | Visual Studio 2019 or 2022 (“Desktop development with C++” workload) + Windows SDK |
| CMake | ≥ 3.16 |
| **FBX SDK** | **2020.x (tested with 2020.3.9)**; download it yourself from Autodesk, see below |
| GPU | OpenGL 3.3 support (GUI only) |

> **About the FBX SDK**: the FBX SDK is proprietary Autodesk software and **cannot be distributed with this project**. You must download it yourself and accept Autodesk's license. The other dependencies (GLFW, Dear ImGui, glad, stb) are vendored under `libs/`, so there is nothing else to fetch.

## Build from Source

### 1. Get the FBX SDK

1. Go to the [Autodesk FBX SDK download page](https://www.autodesk.com/developer-network/platform-technologies/fbx-sdk-2020-0) (an Autodesk account is required) and install the Windows version of **FBX SDK 2020.0 / 2020.3**.
2. The default install location is `C:\Program Files\Autodesk\FBX\FBX SDK\2020.x.x\`, which CMake **auto-detects**.
3. If it lives somewhere else, pass `-DFBX_SDK_ROOT=<SDK dir>`, or unpack the SDK into `libs/fbx-sdk/`.

### 2. Configure and build

**Option A: plain CMake (recommended)**

```bat
git clone https://github.com/laitans/fbx2spine.git
cd fbx2spine
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
:: add -DFBX_SDK_ROOT="D:/FBX SDK/2020.3.9" if the SDK is not in the default location
cmake --build build --config Release
```

The outputs land in `build\Release\`: `FBX2Spine_CLI.exe`, `FBX2Spine_GUI.exe`, and a copy of `libfbxsdk.dll` (both executables depend on it and it must sit in the same directory).

**Option B: the bundled script (CMake + Ninja, bypassing MSBuild)**

In some automation / agent environments `MSBuild.exe` crashes on startup. `run_build.py` sets up the MSVC environment variables by hand and drives CMake with Ninja; it can be run from any directory:

```bat
python run_build.py                  :: CLI only
python run_build.py FBX2Spine_GUI    :: GUI (several targets may be given)
```

Optional environment variables: `FBX_SDK_ROOT` (SDK directory), `VSINSTALLDIR` (Visual Studio install directory; located through vswhere by default), `FBX2SPINE_BUILD_DIR` (build directory, default `build_ninja/`).

**Common CMake options**

| Option | Default | Description |
|--------|---------|-------------|
| `BUILD_CLI` | `ON` | Build the command-line tool |
| `BUILD_GUI` | `ON` | Build the graphical tool |
| `BUILD_TESTS` | `OFF` | Build the GTest unit tests (requires GTest) |
| `FBX_SDK_ROOT` | auto-detected | FBX SDK root directory |

## Publish a Release (CI build on tag)

The repository ships a GitHub Actions workflow ([`.github/workflows/release.yml`](.github/workflows/release.yml)): pushing a tag that starts with `v` builds the CLI and GUI on a GitHub-hosted Windows runner and attaches the archive to that tag's Release automatically:

```bat
git tag v3.1.0
git push origin v3.1.0
:: when CI finishes, FBX2Spine-v3.1.0-win64.zip appears on the Releases page
```

Archive contents: `FBX2Spine_CLI.exe`, `FBX2Spine_GUI.exe`, `libfbxsdk.dll` (must stay next to the executables at runtime), `mapping/mixamo_mapping.txt`, README files and the user manual.

### One-time setup: give CI private access to the FBX SDK

The FBX SDK is proprietary Autodesk software: it cannot go into the repository and there is no public download channel for CI. On a machine that **has the FBX SDK installed and where `git push` can log in to GitHub**, run once:

```bat
python scripts/setup_fbx_sdk_secret.py
```

The script takes care of everything:

1. builds a minimal archive from your local SDK install (headers + x64 import libraries + `libfbxsdk.dll`, about 40 MB);
2. creates a **private** repository `fbx-sdk-private` under your GitHub account and pushes the archive there;
3. registers a **read-only** deploy key for that private repository and stores the private half in this repository as the secret `FBX_SDK_SSH_KEY`;
4. writes the private repository's URL into this repository's variable `FBX_SDK_REPO`.

It uses the GitHub login that Git Credential Manager already stores on the machine. The login token is only used for the API requests of this one run — it is never printed, never written to disk and never handed to CI; CI only receives a read-only key that can read that single private repository. The script can be re-run safely; add `--dry-run` to see what it would do without touching GitHub. Further options (`--sdk-dir`, `--zip`, `--token-env`, …) are listed by `python scripts/setup_fbx_sdk_secret.py --help`.

> Alternative: you can also zip the SDK directory yourself, host it in private storage, and set `FBX_SDK_URL` (direct link) plus `FBX_SDK_SHA256` (optional checksum) under **Settings → Secrets and variables → Actions**. The workflow supports both methods.

Without any of this, CI fails in the very first step and points you to the script. You can also run the whole pipeline from the **Actions** page with **Run workflow** (that only uploads the build as a workflow artifact; no Release is created).

## Quick Start (CLI)

```bat
FBX2Spine_CLI --input character.fbx --output output/character
```

On success you get three files under `output/`:

```
output/
├── character.json    :: Spine 4.1 skeletal animation data (bones, slots, skins, animation)
├── character.atlas   :: atlas description
└── character.png     :: atlas texture
```

> `--output` is a **base path without extension**; missing directories are created automatically.

## CLI Reference

### Animation

| Option | Default | Description |
|--------|---------|-------------|
| `--input <path>` | *required* | Input FBX file |
| `--output <path>` | *required* | Output base path (no extension) |
| `--fps <rate>` | 30 | Sampling rate |
| `--animation <name\|idx>` | first | Animation to export (name or index) |
| `--list-animations` | | List every animation in the FBX and exit |
| `--scale <factor>` | 1.0 | Position scale |
| `--epsilon <value>` | 0.01 | Keyframe simplification threshold; smaller = finer and larger file |
| `--mapping <path>` | | Bone mapping file (see `mapping/mixamo_mapping.txt`) |

### Camera

| Option | Description |
|--------|-------------|
| `--yaw <degrees>` | Camera azimuth. The camera looks along `(cos yaw, 0, sin yaw)`; pitch is 0 |
| `--pitch <degrees>` | Camera pitch (−89 to 89); must come after `--yaw` to be combined with it |
| `--front` | Default. Fixed-axis mode, looking along `+X` (equivalent to `--yaw 0`) |
| `--side` | Fixed-axis mode, looking along `+Z` (equivalent to `--yaw 90`) |
| `--preset <name>` | Sets the view direction in one go, see the table below |
| `--flip-x` / `--flip-y` | Flip the given axis; off by default |

`--preset` to yaw mapping:

| `--preset` | Equivalent yaw | `--preset` | Equivalent yaw |
|------------|----------------|------------|----------------|
| `front` | 0 | `back` | 180 |
| `left` | 90 | `right` | 270 |
| `3q-fl` | 45 | `3q-fr` | 315 |

> ⚠️ **Known inconsistency in the view names (kept for backward compatibility)**: FBX files from different sources use different facing conventions, and the CLI's `--preset` names were written assuming “`front` = yaw 0”, while the GUI presets and the `--help` text assume “yaw 0 = left, yaw 90 = front” (GUI: Left Side = 0, Front View = 90, Right Side = 180, Back View = 270). So **don't guess the direction from a name**: pick the view in the GUI's 3D preview, note the **Yaw / Pitch** values, and pass the same numbers with `--yaw` / `--pitch` on the CLI to get an identical result.

### Atlas

| Option | Default | Description |
|--------|---------|-------------|
| `--width` / `--height` | 512 | Atlas canvas size |
| `--texture-size <px>` | 2048 | Maximum texture edge packed into the atlas; `0` = keep original size |
| `--no-textures` | off | Don't extract textures or generate the atlas (JSON only) |

### Advanced

| Option | Default | Description |
|--------|---------|-------------|
| `--backface-cull <val>` | −0.5 | Back-face culling threshold; smaller = more aggressive, `0` = disabled |
| `--max-depth-segments <n>` | 4 | Maximum depth segments per mesh; more = more accurate occlusion and a bigger file, `1` = segmentation off |
| `--deform` | off | Enable free-form deformation correction tracks; improves the shape of strongly twisted areas such as shoulders and elbows, but grows the JSON roughly 3× |
| `--no-root-motion` | off | Disable automatic root-motion removal |
| `--root-bone <name>` | auto | Bone used for root-motion removal |

### General

| Option | Description |
|--------|-------------|
| `--log <path>` | Log output file |
| `--log-level <level>` | `DEBUG` / `INFO` / `WARN` / `ERROR`, default `INFO` |
| `--help` | Print help |

### Examples

```bat
:: List the animations inside an FBX
FBX2Spine_CLI --input character.fbx --list-animations

:: Export with a view picked in the GUI preview (90 / 45 are the Yaw values shown there)
FBX2Spine_CLI --input character.fbx --output out\character_90  --yaw 90
FBX2Spine_CLI --input character.fbx --output out\character_45  --yaw 45 --pitch -10

:: Colour blocks on a rotating part: raise the depth segments
FBX2Spine_CLI --input dance.fbx --output out\dance --yaw 90 --max-depth-segments 12

:: Smallest possible file
FBX2Spine_CLI --input dance.fbx --output out\dance_small --yaw 90 --max-depth-segments 1 --texture-size 1024

:: Batch conversion (PowerShell)
Get-ChildItem *.fbx | ForEach-Object {
    .\FBX2Spine_CLI --input $_ --output "output\$($_.BaseName)" --yaw 90
}
```

## GUI

Double-click `FBX2Spine_GUI.exe`. The left column holds files and parameters; the right column holds the 3D preview and the animation playback controls.

1. **Input FBX** → `Browse` to choose a file → `Load Preview` to load the 3D preview (drag with the left button to orbit, right button to pan, wheel to zoom).
2. **Camera Direction**: pick a preset (Front View / Left Side / Back View / Right Side / 3/4 …) or drag **Yaw / Pitch** directly. This camera is the one used for the export.
3. Tune **Scale Factor**, **Simplification Epsilon**, **Root Motion**, **Backface Culling**, **Deform Correction**, **Projection** (perspective on/off) and **Image & Atlas Settings** (canvas size, max texture, depth segments) as needed. If the FBX contains several animations, choose one under **Animation Selection**.
4. Click **Convert**. The progress bar and log area show the status.

On startup the GUI automatically loads `Standard_Walk.fbx` as a preview sample if it exists in the working directory (or under `data\` or `build_test\`).

The GUI also has an unattended batch mode:

```bat
FBX2Spine_GUI.exe --batch --input character.fbx --output output/character ^
    [--fps 30] [--yaw 90] [--pitch 0] [--scale 1.0] [--deform 0|1] [--persp 0|1]
```

At runtime it writes `FBX2Spine_GUI_debug.log` (log) and `imgui.ini` (UI layout) into the working directory.

## Previewing Exported Files (Spine Player)

`spine_player_web/spine_viewer.html` is an offline player built on the official **spine-player** (the spine-ts runtime) for checking export results.

**Ways to open it**

- Double-click `spine_viewer.html` (`file://`), then use the **JSON / Atlas / PNG** toolbar buttons to pick the three files, or **drag and drop** all three onto the player area;
- or serve the directory over a local HTTP server (this also enables `?auto=1&name=<base name>` to auto-load `<name>.json/.atlas/.png` from the same directory):

  ```bat
  cd spine_player_web
  python -m http.server 8000
  :: open http://localhost:8000/spine_viewer.html?auto=1&name=character in a browser
  ```

**Player features**: play / pause, timeline scrubbing, playback speed, bone debug rendering, fit to view; the Inspector panel on the right (hotkey `P`) shows the bone hierarchy, slots, atlas contents and the log. Other hotkeys: `Space` play/pause, `F` fit to view, `←/→` step 0.1 s.

## Using the Exported Assets at Runtime

- The three files must **share the same base name** and sit in the **same directory** — that is how the Spine runtime locates the atlas.
- The output is **Spine 4.1 JSON**; use a 4.1.x runtime (a version mismatch fails to load).
- Verified to load directly in the Spine runtimes of WeChat Mini Games / web. In engines such as Cocos Creator, drop the three files into the assets folder together and assign them to a Spine component.
- Runtimes ignore the custom `renderTriangles` field in the JSON (used only by the player in this repository to render front-facing triangles); it does not affect loading in standard runtimes.

## Project Layout

```
fbx2spine/
├── CMakeLists.txt
├── run_build.py              :: CMake + Ninja build script (bypasses MSBuild)
├── .github/workflows/release.yml :: release CI on tag (build -> package -> attach to Release)
├── scripts/setup_fbx_sdk_secret.py :: one-time setup so CI can fetch the FBX SDK privately
├── src/
│   ├── App/                  :: entry points: CLI (main.cpp), GUI (GUI.cpp), 3D preview (PreviewRenderer.cpp)
│   ├── Core/                 :: conversion core
│   │   ├── FBXLoader.cpp     ::   FBX loading, axis/unit normalization, skeleton & animation extraction
│   │   ├── Projector.cpp     ::   3D → 2D projection (orthographic / perspective)
│   │   ├── Retargeter.cpp    ::   bone mapping and retargeting
│   │   ├── KeyframeSimplifier.cpp :: keyframe simplification
│   │   ├── SpineAtlasExporter.cpp :: mesh extraction, texture packing, depth segmentation
│   │   ├── SpineExporter.cpp ::   Spine JSON writer
│   │   ├── ImageExporter.cpp ::   PNG writer
│   │   └── ConversionPipeline.cpp :: chains the steps above, builds slots / skins / timelines
│   └── Utils/                :: logging, error codes, math helpers
├── include/                  :: headers matching src/
├── libs/                     :: vendored third-party libraries: glfw, imgui, glad, stb
├── mapping/mixamo_mapping.txt :: Mixamo bone-name mapping
├── tests/                    :: GTest unit tests
├── spine_player_web/         :: offline Spine player
└── docs/                     :: user manual, performance report
```

### Running the unit tests

Install GTest, then enable `BUILD_TESTS` at configure time:

```bat
cmake -S . -B build -DBUILD_TESTS=ON
cmake --build build --config Release
build\Release\FBX2Spine_Tests.exe
```

## Known Limitations

- **Windows only**: depends on the Windows FBX SDK and the Win32 API; CMake stops with an error on other platforms.
- **JSON output only** — no `.skel` binary. Long animations can produce JSON files of 10+ MB.
- **Depth sorting is approximate**: a 2D runtime has no real Z-buffer. Strongly rotating, interpenetrating limbs can still show front/back occlusion errors (visible as colour blocks). Try a higher `--max-depth-segments`, `--deform`, or a different camera angle.
- **65535 vertices per attachment** at most (16-bit indices). Decimate very high-poly models first.
- **Size reference**: for a 28-second Mixamo dance clip at 30 fps with default settings the JSON is about 13 MB; with `--deform` about 42 MB. Use `--max-depth-segments 1`, a lower `--fps` or a smaller `--texture-size` to shrink further.
- **Tested mainly with Mixamo skeletons and orientations**; for FBX files from other pipelines, check the view and skeleton in the GUI preview first.
- **Conversion time** grows with “frame count × depth segments”; long animations with many segments can take from tens of seconds to several minutes.

## Third-Party Libraries and Licenses

| Component | Used for | License |
|-----------|----------|---------|
| [Autodesk FBX SDK](https://www.autodesk.com/products/fbx/overview) | Reading FBX | Proprietary Autodesk license, **not included in this repository**; download it yourself and accept its terms |
| [GLFW](https://www.glfw.org/) 3.3.8 | GUI window (`libs/glfw`) | zlib/libpng |
| [Dear ImGui](https://github.com/ocornut/imgui) 1.89.4 | GUI (`libs/imgui`) | MIT |
| [glad](https://gen.glad.sh/) | OpenGL loader (`libs/glad`) | Generated loader code is in the public domain (see the glad project's license notes) |
| [stb](https://github.com/nothings/stb) | Image reading/writing (`libs/stb`) | MIT / public domain |
| [spine-player](https://github.com/EsotericSoftware/spine-runtimes) (spine-ts runtime) | Preview player in `spine_player_web/` | Distributed under the [Spine Runtimes License](https://github.com/EsotericSoftware/spine-runtimes/blob/4.1/LICENSE); using the Spine runtime requires complying with Esoteric Software's terms |

**This project itself does not yet declare an open-source license** (all rights reserved by default). If you want to reuse or redistribute it, please contact the author first, or add the `LICENSE` you would like to see.

## Documentation

The documents below are written in Chinese.

- [User manual](docs/使用手册.md): detailed GUI / CLI / player instructions and FAQ
- [Performance report](docs/性能优化报告.md)
- [Dependency notes](libs/README.md)
