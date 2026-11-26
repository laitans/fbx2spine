# FBX2Spine Dependencies

本目录存放 FBX2Spine 的外部依赖。除 FBX SDK 外，其余库都已直接放在仓库里，克隆后即可编译。

## 1. FBX SDK（必需，**不随仓库分发**）

FBX SDK 是 Autodesk 的专有软件，需要自行下载并同意 Autodesk 的许可协议。

- 下载：<https://www.autodesk.com/developer-network/platform-technologies/fbx-sdk-2020-0>（需要 Autodesk 账号）
- 版本：2020.x（在 2020.3.9 上测试）
- 安装到默认位置 `C:\Program Files\Autodesk\FBX\FBX SDK\2020.x.x\` 时 CMake 会自动探测；
  安装到其他位置请用 `-DFBX_SDK_ROOT=<SDK 目录>` 指定，或解压到本目录下的 `libs/fbx-sdk/`
  （`libs/fbx-sdk/` 已被 `.gitignore` 忽略，不要提交）。期望结构：

  ```
  libs/fbx-sdk/
  ├── include/
  └── lib/x64/release/   (libfbxsdk-md.lib 等导入库 + libfbxsdk.dll)
  ```

- 程序运行时动态链接 FBX SDK，`libfbxsdk.dll` 必须与 exe 同目录（构建时自动拷贝）。

## 2. GLFW 3.3.8（GUI 需要，已内置）

- 位置：`libs/glfw/`（`include/` + `lib/`，含静态库 `glfw3.lib`）
- 来源：<https://www.glfw.org/>
- 许可：zlib/libpng

## 3. Dear ImGui 1.89.4（GUI 需要，已内置）

- 位置：`libs/imgui/`（核心文件 + `backends/`）
- 来源：<https://github.com/ocornut/imgui>
- 许可：MIT

## 4. glad（GUI 需要，已内置）

- 位置：`libs/glad/`（`include/glad/glad.h`、`src/glad.c`）
- 来源：<https://gen.glad.sh/>
- 生成的加载器代码为公共领域

## 5. stb_image / stb_image_write（已内置）

- 位置：`libs/stb/`
- 来源：<https://github.com/nothings/stb>
- 许可：MIT / 公共领域

## 构建步骤

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

详见仓库根目录 README 的「从源码构建」。

## 说明

- 只需要 CLI 时，配置时加 `-DBUILD_GUI=OFF`。
- 需要单元测试时加 `-DBUILD_TESTS=ON`（需已安装 GTest）。
