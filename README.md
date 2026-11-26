# FBX2Spine

**简体中文** | [English](README.en.md)

**把 FBX 3D 角色动画转换成 Spine 4.1 骨骼动画资源（`.json` + `.atlas` + `.png`）的 Windows 桌面工具，带 CLI、GUI 和离线预览播放器。**

输入一个带蒙皮网格和动画的 `.fbx`（典型场景是 [Mixamo](https://www.mixamo.com/) 导出的角色），选定相机角度，FBX2Spine 会：

- 把 3D 骨骼投影成 Spine 骨骼，并生成逐骨骼的关键帧动画；
- 把模型网格转换成 Spine **带权重网格附件（weighted mesh）**，纹理打包成图集；
- 逐帧处理三角形的深度顺序，尽量还原 3D 的前后遮挡关系；
- 一次性输出三个文件，可直接被任何 **Spine 4.1 运行时**加载（微信小游戏、Cocos Creator、Web、原生等），无需在 Spine 编辑器里二次加工。

> 当前版本 **v3.1.0**，仅支持 **Windows x64**。

---

## 目录

- [功能特性](#功能特性)
- [工作原理](#工作原理)
- [环境要求](#环境要求)
- [从源码构建](#从源码构建)
- [发布 Release（tag 触发 CI 自动构建）](#发布-release-tag-触发-ci-自动构建)
- [快速开始（CLI）](#快速开始cli)
- [CLI 参数详解](#cli-参数详解)
- [GUI 使用](#gui-使用)
- [预览导出结果（Spine 播放器）](#预览导出结果spine-播放器)
- [在运行时中使用导出资源](#在运行时中使用导出资源)
- [项目结构](#项目结构)
- [已知限制](#已知限制)
- [第三方库与许可](#第三方库与许可)
- [文档](#文档)

---

## 功能特性

| 类别 | 说明 |
|------|------|
| 输入 | 带蒙皮网格 + 骨骼动画的 FBX 文件（主要针对 Mixamo 角色测试） |
| 骨骼 | 3D 骨骼 → 2D 投影，生成 Spine 骨骼层级；可选 Mixamo 骨骼名映射（`mapping/mixamo_mapping.txt`） |
| 网格 | 生成 Spine 带权重网格附件，顶点随骨骼做线性混合蒙皮（LBS） |
| 纹理 | 自动提取 FBX 中的纹理并打包成图集 PNG，可限制最大纹理尺寸（默认 2048） |
| 相机 | 前 / 后 / 左 / 右 / 3-4 视角预设，或任意 yaw / pitch；正交（CLI 默认）或透视投影；X / Y 翻转 |
| 深度 | 背面剔除、按深度分段生成多个附件并用 attachment / drawOrder 时间轴切换，缓解旋转时的前后遮挡错误（色块） |
| 体积 | 关键帧简化、根运动移除、deform 轨道默认关闭（体积约小一个数量级） |
| 多动画 | 可列出 FBX 中的全部动画并指定导出哪一个 |
| 易用性 | CLI（批量脚本）、GUI（实时 3D 预览 + 调参）、离线 Spine 播放器；支持中文路径 |
| 输出 | Spine **4.1** JSON + Atlas + PNG，三个文件同名 |

## 工作原理

```
FBX 文件
  │
  ├─ 骨骼 ──► 轴/单位归一化 ──► 2D 投影 ──► 关键帧简化 ──► Spine 骨骼 + 动画轨道
  │
  └─ 网格 ──► 逐帧 LBS 蒙皮 ──► 2D 投影 ──► 三角形深度排序 / 背面剔除
                                         │
                                         ├─ 按深度切分成若干“分段附件”
                                         └─ attachment + drawOrder 时间轴（切换分段、调整槽位顺序）
  │
  └─ 纹理 ──► 提取 / 缩放 ──► 打包图集 ──► PNG + Atlas
                                             │
                              <名称>.json + <名称>.atlas + <名称>.png
```

几个关键设计：

- **骨骼动画**：3D 骨骼的世界变换投影到屏幕平面，输出为 setup pose 上的偏移量（`translate` / `rotate` / `scale`），并用 Douglas-Peucker 风格的阈值做关键帧简化。
- **网格附件**：每个身体部位（头、躯干、四肢……）生成一个 Spine 网格附件，顶点权重直接来自 FBX 蒙皮，因此肢体跟随骨骼运动。
- **深度分段**：2D 运行时没有真正的 Z 缓冲，三角形的前后关系靠槽位顺序表达。工具会逐帧计算三角形深度顺序，把顺序差异较大的帧段拆成独立附件（`_s0`、`_s1`…），通过 attachment 时间轴在运行时切换。`--max-depth-segments` 越大遮挡越准确，文件也越大。
- **根运动移除**：默认去掉根骨骼的线性位移，让角色原地播放。

## 环境要求

| 项目 | 要求 |
|------|------|
| 操作系统 | Windows 10 / 11 x64 |
| 编译器 | Visual Studio 2019 或 2022（“使用 C++ 的桌面开发”工作负载）+ Windows SDK |
| CMake | ≥ 3.16 |
| **FBX SDK** | **2020.x（在 2020.3.9 上测试）**，需自行从 Autodesk 下载，见下文 |
| 显卡 | 支持 OpenGL 3.3（仅 GUI 需要） |

> **关于 FBX SDK**：FBX SDK 是 Autodesk 的专有软件，**不能随本项目分发**，需要你自己下载并同意 Autodesk 的许可协议。其他依赖（GLFW、Dear ImGui、glad、stb）已直接放在 `libs/` 下，无需另外下载。

## 从源码构建

### 1. 获取 FBX SDK

1. 前往 [Autodesk FBX SDK 下载页](https://www.autodesk.com/developer-network/platform-technologies/fbx-sdk-2020-0)（需要 Autodesk 账号），下载 **FBX SDK 2020.0 / 2020.3** 的 Windows 版本并安装。
2. 默认安装到 `C:\Program Files\Autodesk\FBX\FBX SDK\2020.x.x\`，CMake 会**自动探测**这个位置。
3. 如果装在别处，用 `-DFBX_SDK_ROOT=<SDK 目录>` 指定，或把 SDK 解压到 `libs/fbx-sdk/`。

### 2. 配置并编译

**方式 A：标准 CMake（推荐）**

```bat
git clone https://github.com/laitans/fbx2spine.git
cd fbx2spine
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
:: SDK 不在默认位置时追加：-DFBX_SDK_ROOT="D:/FBX SDK/2020.3.9"
cmake --build build --config Release
```

产物在 `build\Release\`：`FBX2Spine_CLI.exe`、`FBX2Spine_GUI.exe`，以及自动拷贝过来的 `libfbxsdk.dll`（两个 exe 都依赖它，需放在同一目录）。

**方式 B：随仓库提供的脚本（CMake + Ninja，绕开 MSBuild）**

在某些自动化 / Agent 环境里 `MSBuild.exe` 会启动即崩溃，`run_build.py` 手动搭建 MSVC 环境变量并用 Ninja 驱动编译，可在任意目录运行：

```bat
python run_build.py                  :: 只编译 CLI
python run_build.py FBX2Spine_GUI    :: 编译 GUI（可同时写多个目标）
```

可选环境变量：`FBX_SDK_ROOT`（SDK 目录）、`VSINSTALLDIR`（VS 安装目录，默认通过 vswhere 自动定位）、`FBX2SPINE_BUILD_DIR`（构建目录，默认 `build_ninja/`）。

**常用 CMake 选项**

| 选项 | 默认 | 说明 |
|------|------|------|
| `BUILD_CLI` | `ON` | 构建命令行版 |
| `BUILD_GUI` | `ON` | 构建图形界面版 |
| `BUILD_TESTS` | `OFF` | 构建 GTest 单元测试（需要已安装 GTest） |
| `FBX_SDK_ROOT` | 自动探测 | FBX SDK 根目录 |

## 发布 Release（tag 触发 CI 自动构建）

仓库自带 GitHub Actions 工作流（[`.github/workflows/release.yml`](.github/workflows/release.yml)）：推送 `v` 开头的 tag 时，会在 GitHub 的 Windows 构建机上编译 CLI 和 GUI，并把压缩包自动挂到该 tag 的 Release 上：

```bat
git tag v3.1.0
git push origin v3.1.0
:: CI 跑完后，在仓库 Releases 页得到 FBX2Spine-v3.1.0-win64.zip
```

压缩包内容：`FBX2Spine_CLI.exe`、`FBX2Spine_GUI.exe`、`libfbxsdk.dll`（运行时须与 exe 同目录）、`mapping/mixamo_mapping.txt`、README 与使用手册。

### 首次使用前：让 CI 能私下拿到 FBX SDK（一次性）

FBX SDK 是 Autodesk 专有软件，不能放进公开仓库，CI 也没有公开下载渠道。在**已安装 FBX SDK、且 `git push` 能正常登录 GitHub** 的机器上运行一次：

```bat
python scripts/setup_fbx_sdk_secret.py
```

脚本会自动完成：

1. 从本机的 SDK 安装目录打出精简包（头文件 + x64 导入库 + `libfbxsdk.dll`，约 40 MB）；
2. 在你的 GitHub 账号下创建一个**私有**仓库 `fbx-sdk-private`，把精简包推上去；
3. 为这个私有仓库注册一把**只读**部署密钥，私钥以 secret `FBX_SDK_SSH_KEY` 存入本仓库；
4. 把私有仓库地址写入本仓库的变量 `FBX_SDK_REPO`。

脚本使用 Git 凭据管理器里已保存的 GitHub 登录。登录令牌只用于这一次的 API 请求，不打印、不落盘，也不会交给 CI；CI 拿到的只是一把只能读那一个私有仓库的只读密钥。脚本可以重复执行；想先看它会做什么，加 `--dry-run`。其它选项（`--sdk-dir`、`--zip`、`--token-env` 等）见 `python scripts/setup_fbx_sdk_secret.py --help`。

> 备选方式：也可以自己把 SDK 目录压缩后托管到私有存储，并在仓库 **Settings → Secrets and variables → Actions** 里设置 `FBX_SDK_URL`（直链）和 `FBX_SDK_SHA256`（可选校验值）。工作流两种方式都支持。

没做任何配置时，CI 会在第一步直接报错并提示运行上面的脚本。也可以在仓库 **Actions** 页面手动 **Run workflow** 测试整条流程（此时只上传构建产物作为 artifact，不创建 Release）。

## 快速开始（CLI）

```bat
FBX2Spine_CLI --input character.fbx --output output/character
```

成功后在 `output/` 下得到三个文件：

```
output/
├── character.json    :: Spine 4.1 骨骼动画数据（骨骼、槽位、皮肤、动画）
├── character.atlas   :: 图集描述
└── character.png     :: 图集纹理
```

> `--output` 是**不含扩展名的基础路径**，目录不存在会自动创建。

## CLI 参数详解

### 动画

| 参数 | 默认 | 说明 |
|------|------|------|
| `--input <path>` | *必填* | 输入 FBX 文件 |
| `--output <path>` | *必填* | 输出基础路径（不含扩展名） |
| `--fps <rate>` | 30 | 采样帧率 |
| `--animation <name\|idx>` | 第一个 | 要导出的动画（名称或序号） |
| `--list-animations` | | 列出 FBX 中全部动画后退出 |
| `--scale <factor>` | 1.0 | 位置缩放 |
| `--epsilon <value>` | 0.01 | 关键帧简化阈值，越小越精细、文件越大 |
| `--mapping <path>` | | 骨骼映射文件（见 `mapping/mixamo_mapping.txt`） |

### 相机

| 参数 | 说明 |
|------|------|
| `--yaw <degrees>` | 相机方位角。相机观察方向 = `(cos yaw, 0, sin yaw)`，pitch 固定为 0 |
| `--pitch <degrees>` | 相机俯仰角（−89 ~ 89），需写在 `--yaw` 之后才会与之组合 |
| `--front` | 默认值。固定轴向模式，观察方向 = `+X`（等价于 `--yaw 0`） |
| `--side` | 固定轴向模式，观察方向 = `+Z`（等价于 `--yaw 90`） |
| `--preset <name>` | 一键设置观察方向，见下表 |
| `--flip-x` / `--flip-y` | 翻转对应轴，默认关闭 |

`--preset` 与 yaw 的对应关系：

| `--preset` | 等效 yaw | `--preset` | 等效 yaw |
|------------|---------|------------|---------|
| `front` | 0 | `back` | 180 |
| `left` | 90 | `right` | 270 |
| `3q-fl` | 45 | `3q-fr` | 315 |

> ⚠️ **视角命名的已知不一致（历史兼容，暂未改动）**：不同来源的 FBX 朝向约定不同，而且 CLI 里 `--preset` 的名字是按“`front` = yaw 0”写的，GUI 预设和 `--help` 文案则是按“yaw 0 = 左、yaw 90 = 正面”写的（GUI：Left Side = 0、Front View = 90、Right Side = 180、Back View = 270）。因此**不要依赖名字猜方向**：先在 GUI 的 3D 预览里选好视角，记下 **Yaw / Pitch** 数值，CLI 里用 `--yaw` / `--pitch` 传同样的数值，结果与 GUI 一致。

### 图集

| 参数 | 默认 | 说明 |
|------|------|------|
| `--width` / `--height` | 512 | 图集画布尺寸 |
| `--texture-size <px>` | 2048 | 打包进图集的最大纹理边长，`0` = 保持原尺寸 |
| `--no-textures` | 关 | 不提取纹理、不生成图集（只输出 JSON） |

### 高级

| 参数 | 默认 | 说明 |
|------|------|------|
| `--backface-cull <val>` | −0.5 | 背面剔除阈值，越小剔除越激进，`0` = 关闭 |
| `--max-depth-segments <n>` | 4 | 每个网格的最大深度分段数；越大遮挡越准、文件越大，`1` = 关闭分段 |
| `--deform` | 关 | 开启自由变形（deform）修正轨道；能改善肩、肘等大幅扭转部位的形状，但 JSON 体积会增大约 3 倍 |
| `--no-root-motion` | 关 | 关闭自动根运动移除 |
| `--root-bone <name>` | 自动 | 指定用于移除根运动的骨骼 |

### 通用

| 参数 | 说明 |
|------|------|
| `--log <path>` | 日志输出文件 |
| `--log-level <level>` | `DEBUG` / `INFO` / `WARN` / `ERROR`，默认 `INFO` |
| `--help` | 打印帮助 |

### 示例

```bat
:: 查看 FBX 里有哪些动画
FBX2Spine_CLI --input character.fbx --list-animations

:: 用 GUI 预览中选好的视角导出（这里的 90 / 45 就是 GUI 里显示的 Yaw）
FBX2Spine_CLI --input character.fbx --output out\character_90  --yaw 90
FBX2Spine_CLI --input character.fbx --output out\character_45  --yaw 45 --pitch -10

:: 转动部位出现色块：提高深度分段
FBX2Spine_CLI --input dance.fbx --output out\dance --yaw 90 --max-depth-segments 12

:: 尽量小的文件
FBX2Spine_CLI --input dance.fbx --output out\dance_small --yaw 90 --max-depth-segments 1 --texture-size 1024

:: 批量转换（PowerShell）
Get-ChildItem *.fbx | ForEach-Object {
    .\FBX2Spine_CLI --input $_ --output "output\$($_.BaseName)" --yaw 90
}
```

## GUI 使用

双击 `FBX2Spine_GUI.exe`。界面左栏是文件与参数，右栏是 3D 预览和动画播放控制。

1. **Input FBX** → `Browse` 选择文件 → `Load Preview` 载入 3D 预览（左键拖动旋转、右键拖动平移、滚轮缩放）。
2. **Camera Direction** 选择预设（Front View / Left Side / Back View / Right Side / 3/4 …）或直接拖 **Yaw / Pitch**。这里的相机就是导出所用的相机。
3. 按需调整 **Scale Factor**、**Simplification Epsilon**、**Root Motion**、**Backface Culling**、**Deform Correction**、**Projection**（透视开关）以及 **Image & Atlas Settings**（画布尺寸、最大纹理、深度分段）。FBX 含多个动画时可在 **Animation Selection** 中选择。
4. 点击 **Convert**。进度条和日志区会显示状态。

GUI 启动时如果工作目录下存在 `Standard_Walk.fbx`（或 `data\`、`build_test\` 下的同名文件），会自动加载为预览样例。

GUI 同样支持无人值守的批处理模式：

```bat
FBX2Spine_GUI.exe --batch --input character.fbx --output output/character ^
    [--fps 30] [--yaw 90] [--pitch 0] [--scale 1.0] [--deform 0|1] [--persp 0|1]
```

运行时会在工作目录生成 `FBX2Spine_GUI_debug.log`（日志）和 `imgui.ini`（界面布局）。

## 预览导出结果（Spine 播放器）

`spine_player_web/spine_viewer.html` 是一个基于官方 **spine-player**（spine-ts 运行时）构建的离线播放器，用来检查导出效果。

**打开方式**

- 直接双击 `spine_viewer.html`（`file://`），然后点击工具栏的 **JSON / Atlas / PNG** 按钮选择三个文件，或把三个文件一起**拖入**播放区；
- 或在该目录起一个本地 HTTP 服务后访问（此方式支持 `?auto=1&name=<基础文件名>` 自动加载同目录的 `<名称>.json/.atlas/.png`）：

  ```bat
  cd spine_player_web
  python -m http.server 8000
  :: 浏览器打开 http://localhost:8000/spine_viewer.html?auto=1&name=character
  ```

**播放器功能**：播放 / 暂停、时间轴拖动、变速、骨骼调试渲染、适应画面；右侧 Inspector 面板（快捷键 `P`）可查看骨骼层级、槽位、Atlas 内容和日志。其他快捷键：`Space` 播放暂停、`F` 适应画面、`←/→` 前后 0.1 秒。

## 在运行时中使用导出资源

- 三个文件必须**同名**且放在**同一目录**，这是 Spine 运行时定位图集的方式。
- 输出为 **Spine 4.1 JSON** 格式，请使用 4.1.x 的运行时（版本不匹配会加载失败）。
- 已验证可在微信小游戏 / Web 的 Spine 运行时中直接加载；在 Cocos Creator 等引擎中，把三个文件一起放进资源目录并关联到 Spine 组件即可。
- 运行时会忽略 JSON 里的自定义字段 `renderTriangles`（仅供仓库内的播放器渲染正面三角形使用），不影响标准运行时加载。

## 项目结构

```
fbx2spine/
├── CMakeLists.txt
├── run_build.py              :: CMake + Ninja 构建脚本（绕开 MSBuild）
├── .github/workflows/release.yml :: 打 tag 触发的发布 CI（编译 → 打包 → 挂到 Release）
├── scripts/setup_fbx_sdk_secret.py :: 一次性配置：让 CI 能私下获取 FBX SDK
├── src/
│   ├── App/                  :: 程序入口：CLI (main.cpp)、GUI (GUI.cpp)、3D 预览 (PreviewRenderer.cpp)
│   ├── Core/                 :: 转换核心
│   │   ├── FBXLoader.cpp     ::   FBX 读取、轴/单位归一化、骨骼与动画提取
│   │   ├── Projector.cpp     ::   3D → 2D 投影（正交 / 透视）
│   │   ├── Retargeter.cpp    ::   骨骼映射与重定向
│   │   ├── KeyframeSimplifier.cpp :: 关键帧简化
│   │   ├── SpineAtlasExporter.cpp :: 网格提取、纹理打包、深度分段
│   │   ├── SpineExporter.cpp ::   Spine JSON 写出
│   │   ├── ImageExporter.cpp ::   PNG 写出
│   │   └── ConversionPipeline.cpp :: 串联以上步骤，生成槽位 / 皮肤 / 时间轴
│   └── Utils/                :: 日志、错误码、数学工具
├── include/                  :: 与 src 对应的头文件
├── libs/                     :: 已内置的第三方库：glfw、imgui、glad、stb
├── mapping/mixamo_mapping.txt :: Mixamo 骨骼名映射
├── tests/                    :: GTest 单元测试
├── spine_player_web/         :: 离线 Spine 播放器
└── docs/                     :: 使用手册、性能优化报告
```

### 运行单元测试

安装 GTest 后，配置时打开 `BUILD_TESTS`：

```bat
cmake -S . -B build -DBUILD_TESTS=ON
cmake --build build --config Release
build\Release\FBX2Spine_Tests.exe
```

## 已知限制

- **仅 Windows**：依赖 FBX SDK 的 Windows 版本和 Win32 API，CMake 在其他平台会直接报错退出。
- **只输出 JSON**，不生成 `.skel` 二进制；长动画的 JSON 可能有十几 MB。
- **深度排序是近似的**：2D 运行时没有真正的 Z 缓冲。肢体大幅旋转、相互穿插时仍可能出现前后遮挡错误（表现为色块），可尝试提高 `--max-depth-segments`、开启 `--deform` 或换一个相机角度。
- **单附件顶点数上限 65535**（索引为 16 位）。超高面数模型建议先减面。
- **体积参考**：在 Mixamo 的 28 秒舞蹈动画、30fps、默认参数下，JSON 约 13 MB；开启 `--deform` 约 42 MB。可用 `--max-depth-segments 1`、更低的 `--fps`、`--texture-size` 进一步压缩。
- **主要针对 Mixamo 骨骼与朝向测试**，其他管线的 FBX 请先用 GUI 预览确认视角和骨骼。
- **转换耗时**随「帧数 × 深度分段数」增长，长动画配高分段数可能需要数十秒到数分钟。

## 第三方库与许可

| 组件 | 用途 | 许可 |
|------|------|------|
| [Autodesk FBX SDK](https://www.autodesk.com/products/fbx/overview) | 读取 FBX | Autodesk 专有许可，**未包含在本仓库中**，需自行下载并同意其条款 |
| [GLFW](https://www.glfw.org/) 3.3.8 | GUI 窗口（`libs/glfw`） | zlib/libpng |
| [Dear ImGui](https://github.com/ocornut/imgui) 1.89.4 | GUI 界面（`libs/imgui`） | MIT |
| [glad](https://gen.glad.sh/) | OpenGL 加载器（`libs/glad`） | 生成的加载器代码为公共领域（见 glad 项目许可说明） |
| [stb](https://github.com/nothings/stb) | 图片读写（`libs/stb`） | MIT / 公共领域 |
| [spine-player](https://github.com/EsotericSoftware/spine-runtimes)（spine-ts 运行时） | `spine_player_web/` 中的预览播放器 | 依 [Spine Runtimes License](https://github.com/EsotericSoftware/spine-runtimes/blob/4.1/LICENSE) 分发；使用 Spine 运行时需遵守 Esoteric Software 的许可条款 |

**本项目自身尚未声明开源许可证**（默认保留所有权利）。如需复用或二次分发，请先联系作者，或在仓库中添加你希望的 `LICENSE`。

## 文档

- [使用手册](docs/使用手册.md)：GUI / CLI / 播放器的详细操作说明与常见问题
- [性能优化报告](docs/性能优化报告.md)
- [依赖说明](libs/README.md)
