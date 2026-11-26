#include "ConversionPipeline.h"
#include "PreviewRenderer.h"
#include "UnicodePath.h"
#include "Logger.h"
#include "ErrorCode.h"
#include <glad/glad.h>
#include <iostream>
#include <string>
#include <vector>
#include <fstream>
#include <commdlg.h>
#include <shlobj.h>
#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_opengl3.h>
#include <GLFW/glfw3.h>

#ifdef ERROR
#undef ERROR
#endif

struct GUIState {
    char inputFBXPath[512] = "";
    char outputBasePath[512] = "";
    char mappingFile[512] = "";
    double sampleRate = 30.0;
    float scaleFactor = 1.0f;
    bool flipX = false;
    bool flipY = false;
    int cameraPreset = 0;
    float cameraYaw = 90.0f;
    float cameraPitch = 0.0f;
    float previewBrightness = 1.5f;
    float previewZoom = 1.0f;
    float previewPanX = 0.0f;
    float previewPanY = 0.0f;
    float epsilon = 0.01f;
    int spriteWidth = 512;
    int spriteHeight = 512;
    int maxTextureSize = 2048;
    int maxDepthSegments = 4;
    bool extractTextures = true;
    float progress = 0.0f;
    std::string statusMessage = "Ready";
    bool conversionDone = false;
    ConversionError lastError;
    PreviewRenderer previewRenderer;
    bool previewInitialized = false;
    bool previewNeedsReload = false;
    std::string lastLoadedFBXPath;
    float lastFrameTime = 0.0f;
    std::vector<AnimationStackInfo> animationStacks;
    int selectedAnimationIndex = 0;
    bool animationsLoaded = false;
    bool enableRootMotion = true;
    char rootBoneName[128] = "";
    float backfaceCull = -0.5f;
    bool enableDeform = true;
    bool perspectiveProjection = true;
};

bool FileExists(const std::string& path) {
    return UnicodePath::FileExists(path);
}

void ShowHelpMarker(const char* desc) {
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35.0f);
        ImGui::TextUnformatted(desc);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void RenderGUI(GUIState& state) {
    ImGui::SetNextWindowSize(ImVec2(1280, 800), ImGuiCond_FirstUseEver);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 8));
    ImGui::Begin("FBX2Spine Converter", nullptr, ImGuiWindowFlags_NoCollapse);

    ImGui::Text("FBX to Spine Converter v3.1.0");
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::Columns(2, "MainColumns", true);

    ImGui::Text("Input/Output Files");
    ImGui::Spacing();

    ImGui::InputText("Input FBX", state.inputFBXPath, IM_ARRAYSIZE(state.inputFBXPath));
    ImGui::SameLine();
    if (ImGui::Button("Browse##Input")) {
        OPENFILENAMEW ofn = {};
        wchar_t path[MAX_PATH] = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.lpstrFilter = L"FBX Files\0*.fbx\0All Files\0*.*\0\0";
        ofn.lpstrFile = path;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST;
        if (GetOpenFileNameW(&ofn)) {
            std::string utf8Path = UnicodePath::WideToUtf8(path);
            strncpy_s(state.inputFBXPath, utf8Path.c_str(), _TRUNCATE);
            state.previewNeedsReload = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Load Preview")) {
        state.previewNeedsReload = true;
    }

    ImGui::InputText("Output Base Path", state.outputBasePath, IM_ARRAYSIZE(state.outputBasePath));
    ImGui::SameLine();
    if (ImGui::Button("Browse##Output")) {
        BROWSEINFOW bi = {};
        bi.lpszTitle = L"Select Output Folder";
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
        if (pidl) {
            wchar_t path[MAX_PATH] = {};
            if (SHGetPathFromIDListW(pidl, path)) {
                std::string utf8Path = UnicodePath::WideToUtf8(path);
                strncpy_s(state.outputBasePath, utf8Path.c_str(), _TRUNCATE);
            }
            CoTaskMemFree(pidl);
        }
    }
    ImGui::SameLine();
    ShowHelpMarker("Output base path without extension. Generates: .json, .atlas, .png");

    ImGui::InputText("Mapping File", state.mappingFile, IM_ARRAYSIZE(state.mappingFile));
    ImGui::SameLine();
    if (ImGui::Button("Browse##Mapping")) {
        OPENFILENAMEW ofn = {};
        wchar_t path[MAX_PATH] = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.lpstrFilter = L"TXT Files\0*.txt\0All Files\0*.*\0\0";
        ofn.lpstrFile = path;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST;
        if (GetOpenFileNameW(&ofn)) {
            std::string utf8Path = UnicodePath::WideToUtf8(path);
            strncpy_s(state.mappingFile, utf8Path.c_str(), _TRUNCATE);
        }
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::Text("Conversion Settings");
    ImGui::Spacing();

    ImGui::PushItemWidth(200);
    ImGui::InputDouble("Sample Rate (FPS)", &state.sampleRate, 1.0, 10.0, "%.1f");
    ImGui::InputFloat("Scale Factor", &state.scaleFactor, 0.1f, 1.0f, "%.3f");
    ImGui::InputFloat("Simplification Epsilon", &state.epsilon, 0.001f, 0.01f, "%.4f");
    ImGui::PopItemWidth();

    ImGui::Spacing();

    if (ImGui::Checkbox("Flip X", &state.flipX)) {}
    ImGui::SameLine();
    if (ImGui::Checkbox("Flip Y", &state.flipY)) {}

    ImGui::Spacing();
    ImGui::Text("Camera Direction");
    ImGui::Spacing();

    const char* presetNames[] = { "Front View", "Left Side", "Back View", "Right Side", "3/4 Front-Left", "3/4 Front-Right", "Custom" };
    static const float presetYaws[] = { 90, 0, 270, 180, 45, 135, 90 };
    if (ImGui::Combo("Preset", &state.cameraPreset, presetNames, IM_ARRAYSIZE(presetNames))) {
        if (state.cameraPreset < 6) {
            state.cameraYaw = presetYaws[state.cameraPreset];
            state.cameraPitch = 0.0f;
        }
    }

    if (ImGui::SliderFloat("Yaw", &state.cameraYaw, 0.0f, 360.0f, "%.0f deg")) {
        state.cameraPreset = 6;
    }
    ImGui::SameLine();
    float yawInput = state.cameraYaw;
    if (ImGui::InputFloat("##YawInput", &yawInput, 0, 0, "%.0f")) {
        state.cameraYaw = (yawInput < 0) ? 0 : (yawInput > 360) ? 360 : yawInput;
        state.cameraPreset = 6;
    }

    if (ImGui::SliderFloat("Pitch", &state.cameraPitch, -89.0f, 89.0f, "%.0f deg")) {
        state.cameraPreset = 6;
    }
    ImGui::SameLine();
    float pitchInput = state.cameraPitch;
    if (ImGui::InputFloat("##PitchInput", &pitchInput, 0, 0, "%.0f")) {
        state.cameraPitch = (pitchInput < -89) ? -89 : (pitchInput > 89) ? 89 : pitchInput;
        state.cameraPreset = 6;
    }

    ImGui::SliderFloat("Brightness", &state.previewBrightness, 0.5f, 5.0f, "%.1fx");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::Text("Root Motion");
    ImGui::Spacing();
    ImGui::Checkbox("Enable Root Motion Removal", &state.enableRootMotion);
    if (state.enableRootMotion) {
        ImGui::InputText("Root Bone", state.rootBoneName, sizeof(state.rootBoneName),
            ImGuiInputTextFlags_CharsNoBlank);
        ImGui::SameLine(); ShowHelpMarker("Leave empty to auto-detect the first bone without a parent");
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::Text("Backface Culling");
    ImGui::Spacing();
    ImGui::SliderFloat("Cull Threshold", &state.backfaceCull, -1.0f, 0.0f, "%.2f");
    ImGui::SameLine(); ShowHelpMarker("-1.0 = aggressive, -0.5 = default, 0.0 = disabled");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::Text("Deform Correction");
    ImGui::Spacing();
    ImGui::Checkbox("Enable Deform Tracks", &state.enableDeform);
    ImGui::SameLine(); ShowHelpMarker("Per-vertex correction on top of bone animation.\n"
        "OFF (default): pure bone LBS, ~10x smaller JSON, visually identical.\n"
        "ON: adds huge per-frame deform data (150MB+ for 30s clip).");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::Text("Projection");
    ImGui::Spacing();
    ImGui::Checkbox("Perspective Projection", &state.perspectiveProjection);
    ImGui::SameLine(); ShowHelpMarker("Match how a 3D viewer looks: parts nearer the camera\n"
        "are magnified, farther parts shrink.\n"
        "OFF: pure orthographic - limbs pointing at the camera collapse flat.\n"
        "Camera distance is auto (3x model depth).");

    if (!state.animationStacks.empty()) {
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::Text("Animation Selection");
        ImGui::Spacing();

        std::vector<const char*> animNames;
        for (const auto& stack : state.animationStacks) {
            animNames.push_back(stack.name.c_str());
        }

        if (ImGui::Combo("Animation", &state.selectedAnimationIndex, animNames.data(), static_cast<int>(animNames.size()))) {
            Logger::Instance().Info("GUI animation selection changed to: " + state.animationStacks[state.selectedAnimationIndex].name);
        }

        if (state.selectedAnimationIndex >= 0 && state.selectedAnimationIndex < static_cast<int>(state.animationStacks.size())) {
            const auto& selected = state.animationStacks[state.selectedAnimationIndex];
            ImGui::TextDisabled("Duration: %.2fs  Range: %.2f-%.2fs", selected.duration, selected.startTime, selected.stopTime);
        }
    } else if (state.animationsLoaded) {
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::Text("Animation Selection");
        ImGui::Spacing();
        ImGui::TextDisabled("No animations found in FBX file");
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::Text("Image & Atlas Settings");
    ImGui::Spacing();

    ImGui::Checkbox("Extract Textures & Generate Atlas", &state.extractTextures);
    ImGui::PushItemWidth(150);
    ImGui::InputInt("Sprite Width", &state.spriteWidth);
    ImGui::InputInt("Sprite Height", &state.spriteHeight);
    ImGui::InputInt("Max Texture Size", &state.maxTextureSize);
    ImGui::PopItemWidth();
    ImGui::SameLine(); ShowHelpMarker("Max texture dimension in the atlas PNG.\n"
        "Mixamo textures are 4096x4096 (~24MB PNG). 2048 gives ~6MB\n"
        "with no visible quality loss. 0 = keep original size.");

    ImGui::PushItemWidth(150);
    ImGui::InputInt("Max Depth Segments", &state.maxDepthSegments);
    ImGui::PopItemWidth();
    ImGui::SameLine(); ShowHelpMarker("Max depth segments per mesh (default 4).\n"
        "Each segment duplicates vertices/uvs in the JSON, so file size\n"
        "scales with this. More = fewer color-block artifacts on rotating\n"
        "parts. 1 = disable segmentation (smallest file).");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::Button("Convert", ImVec2(150, 40))) {
        if (strlen(state.inputFBXPath) == 0 || strlen(state.outputBasePath) == 0) {
            state.statusMessage = "Error: Please specify input and output base path";
            state.conversionDone = true;
            return;
        }

        state.statusMessage = "Converting...";
        state.progress = 0.0f;
        state.conversionDone = false;

        std::string basePath(state.outputBasePath);

        std::string inputPath(state.inputFBXPath);
        std::string inputStem;
        size_t lastSep = inputPath.find_last_of("/\\");
        if (lastSep != std::string::npos)
            inputStem = inputPath.substr(lastSep + 1);
        else
            inputStem = inputPath;
        size_t dotPos = inputStem.find_last_of('.');
        if (dotPos != std::string::npos)
            inputStem = inputStem.substr(0, dotPos);

        if (!basePath.empty() && basePath.back() != '\\' && basePath.back() != '/')
            basePath += "\\";
        basePath += inputStem;

        ConversionConfig config;
        config.inputFBXPath = std::string(state.inputFBXPath);
        config.exportCfg.outputPath = basePath + ".json";
        config.outputJSONPath = basePath + ".json";
        config.outputAtlasPath = basePath + ".atlas";
        config.outputImagePath = basePath + ".png";
        config.mappingFile = std::string(state.mappingFile);
        config.sampleRate = state.sampleRate;
        config.projection.scaleFactor = state.scaleFactor;
        config.projection.flipX = state.flipX;
        config.projection.flipY = state.flipY;

        const float DEG2RAD = 3.14159265f / 180.0f;
        config.projection.mode = ProjectionMode::CustomView;
        {
            float yawRad = state.cameraYaw * DEG2RAD;
            float pitchRad = state.cameraPitch * DEG2RAD;
            config.projection.viewDirX = cosf(pitchRad) * cosf(yawRad);
            config.projection.viewDirY = sinf(pitchRad);
            config.projection.viewDirZ = cosf(pitchRad) * sinf(yawRad);
            config.projection.upDirX = 0.0f;
            config.projection.upDirY = 1.0f;
            config.projection.upDirZ = 0.0f;
            Logger::Instance().Info("GUI Convert: yaw=" + std::to_string(state.cameraYaw) +
                " pitch=" + std::to_string(state.cameraPitch) +
                " viewDir=(" + std::to_string(config.projection.viewDirX) + "," +
                std::to_string(config.projection.viewDirY) + "," +
                std::to_string(config.projection.viewDirZ) + ")");
        }
        config.simplify.positionEpsilon = state.epsilon;
        config.simplify.rotationEpsilon = state.epsilon * 10.0f;
        config.simplify.scaleEpsilon = state.epsilon * 0.1f;
        config.extractTextures = state.extractTextures;
        config.renderSettings.width = state.spriteWidth;
        config.renderSettings.height = state.spriteHeight;
        config.maxTextureSize = state.maxTextureSize;
        config.maxDepthSegments = (state.maxDepthSegments < 1) ? 1 : state.maxDepthSegments;

        if (state.selectedAnimationIndex >= 0 && state.selectedAnimationIndex < static_cast<int>(state.animationStacks.size())) {
            config.animationName = state.animationStacks[state.selectedAnimationIndex].name;
        }

        config.enableRootMotionRemoval = state.enableRootMotion;
        if (state.rootBoneName[0] != '\0') {
            config.rootBoneName = state.rootBoneName;
        }
        config.backfaceCullThreshold = state.backfaceCull;
        config.enableDeformCorrection = state.enableDeform;
        config.projection.perspective = state.perspectiveProjection;

        ConversionPipeline pipeline;
        pipeline.SetConfig(config);
        ConversionError result = pipeline.Execute();

        state.progress = pipeline.GetProgress();
        state.statusMessage = pipeline.GetStatusMessage();
        state.conversionDone = true;
        state.lastError = result;
    }

    ImGui::SameLine();
    if (ImGui::Button("Clear", ImVec2(80, 40))) {
        state.inputFBXPath[0] = '\0';
        state.outputBasePath[0] = '\0';
        state.mappingFile[0] = '\0';
        state.sampleRate = 30.0;
        state.scaleFactor = 1.0f;
        state.flipX = false;
        state.flipY = false;
        state.cameraPreset = 0;
        state.cameraYaw = 90.0f;
        state.cameraPitch = 0.0f;
        state.epsilon = 0.01f;
        state.spriteWidth = 512;
        state.spriteHeight = 512;
        state.maxTextureSize = 2048;
        state.maxDepthSegments = 4;
        state.extractTextures = true;
        state.enableDeform = true;
        state.perspectiveProjection = true;
        state.progress = 0.0f;
        state.statusMessage = "Ready";
        state.conversionDone = false;
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::Text("Progress: %.1f%%", state.progress * 100.0f);
    ImGui::ProgressBar(state.progress, ImVec2(0, 20));

    ImGui::Spacing();

    ImGui::TextColored(state.conversionDone && state.lastError.IsSuccess() ?
        ImVec4(0, 1, 0, 1) : ImVec4(1, 0.3f, 0.3f, 1),
        "Status: %s", state.statusMessage.c_str());

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::CollapsingHeader("Log", ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto& logs = Logger::Instance().GetLogs();
        ImGui::BeginChild("LogScroll", ImVec2(0, 120), true);
        for (const auto& log : logs) {
            ImGui::TextWrapped("%s", log.c_str());
        }
        if (!logs.empty()) {
            ImGui::SetScrollHereY(1.0f);
        }
        ImGui::EndChild();
    }

    ImGui::NextColumn();

    ImGui::Text("3D Preview");
    ImGui::SameLine();
    ImGui::TextDisabled("(Yaw: %.0f  Pitch: %.0f)", state.cameraYaw, state.cameraPitch);
    ImGui::SameLine();
    ImGui::TextDisabled("| L-Drag:rotate  R-Drag:pan  Wheel:zoom");
    ImGui::Spacing();

    if (state.previewRenderer.HasAnimation()) {
        ImGui::Text("Animation");

        bool isPlaying = state.previewRenderer.IsAnimPlaying();
        ImGui::SameLine();
        if (ImGui::Button(isPlaying ? "Pause" : "Play", ImVec2(60, 0))) {
            if (state.previewRenderer.IsShowBindPose()) {
                state.previewRenderer.SetShowBindPose(false);
            }
            state.previewRenderer.SetAnimPlaying(!isPlaying);
        }
        ImGui::SameLine();
        if (ImGui::Button("Stop")) {
            state.previewRenderer.SetAnimPlaying(false);
            state.previewRenderer.SetAnimCurrentTime(0.0f);
        }
        ImGui::SameLine();
        bool showBind = state.previewRenderer.IsShowBindPose();
        if (ImGui::Checkbox("T-Pose", &showBind)) {
            state.previewRenderer.SetShowBindPose(showBind);
            if (showBind) {
                state.previewRenderer.SetAnimPlaying(false);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset")) {
            state.previewRenderer.SetShowBindPose(false);
            state.previewRenderer.SetAnimPlaying(false);
            state.previewRenderer.SetAnimCurrentTime(0.0f);
            state.cameraYaw = 90.0f;
            state.cameraPitch = 0.0f;
            state.cameraPreset = 0;
            state.previewPanX = 0.0f;
            state.previewPanY = 0.0f;
            state.previewZoom = 1.0f;
            Logger::Instance().Info("GUI: Reset to Anim-pose front view");
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%.2f/%.2fs", state.previewRenderer.GetAnimCurrentTime(), state.previewRenderer.GetAnimDuration());

        float currentTime = state.previewRenderer.GetAnimCurrentTime();
        float duration = state.previewRenderer.GetAnimDuration();
        if (ImGui::SliderFloat("##AnimTime", &currentTime, 0.0f, duration, "%.2fs")) {
            state.previewRenderer.SetAnimCurrentTime(currentTime);
            state.previewRenderer.SetAnimPlaying(false);
        }

        float speed = state.previewRenderer.GetAnimSpeed();
        ImGui::PushItemWidth(120);
        if (ImGui::SliderFloat("Speed", &speed, 0.1f, 3.0f, "%.1fx")) {
            state.previewRenderer.SetAnimSpeed(speed);
        }
        ImGui::PopItemWidth();
        ImGui::Spacing();
    }

    if (state.previewRenderer.HasMesh()) {
        ImVec2 avail = ImGui::GetContentRegionAvail();
        int previewW = ((int)avail.x / 4) * 4;
        int previewH = (((int)avail.y - 30) / 4) * 4;
        if (previewW < 100) previewW = 100;
        if (previewH < 100) previewH = 100;

        state.previewRenderer.Resize(previewW, previewH);
        state.previewRenderer.Render(state.cameraYaw, state.cameraPitch, state.previewBrightness, state.previewZoom, state.previewPanX, state.previewPanY);

        ImGui::Image((void*)(intptr_t)state.previewRenderer.GetTextureID(),
            ImVec2((float)previewW, (float)previewH),
            ImVec2(0, 1), ImVec2(1, 0));

        ImVec2 imageMin = ImGui::GetItemRectMin();
        ImVec2 imageMax = ImGui::GetItemRectMax();
        ImVec2 cursorPos = ImGui::GetCursorPos();
        cursorPos.y -= (float)previewH;
        ImGui::SetCursorPos(cursorPos);
        ImGui::InvisibleButton("##PreviewDrag", ImVec2((float)previewW, (float)previewH),
            ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);

        if (ImGui::IsItemActive()) {
            ImVec2 delta = ImGui::GetIO().MouseDelta;
            if (delta.x != 0.0f || delta.y != 0.0f) {
                if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                    state.cameraYaw += delta.x * 0.5f;
                    state.cameraPitch -= delta.y * 0.5f;
                    if (state.cameraYaw < 0.0f) state.cameraYaw += 360.0f;
                    if (state.cameraYaw >= 360.0f) state.cameraYaw -= 360.0f;
                    if (state.cameraPitch < -89.0f) state.cameraPitch = -89.0f;
                    if (state.cameraPitch > 89.0f) state.cameraPitch = 89.0f;
                    state.cameraPreset = 6;
                }
                if (ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
                    float panSpeed = state.previewZoom * 2.0f;
                    state.previewPanX -= delta.x * panSpeed;
                    state.previewPanY += delta.y * panSpeed;
                }
            }
        }

        if (ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            float wheel = ImGui::GetIO().MouseWheel;
            if (wheel != 0.0f) {
                state.previewZoom *= (wheel > 0.0f) ? 0.9f : 1.1f;
                if (state.previewZoom < 0.1f) state.previewZoom = 0.1f;
                if (state.previewZoom > 10.0f) state.previewZoom = 10.0f;
            }
        }
    } else {
        ImVec2 avail = ImGui::GetContentRegionAvail();
        ImGui::BeginChild("PreviewPlaceholder", ImVec2(avail.x, avail.y - 30), true);
        ImGui::TextColored(ImVec4(0.5f, 0.5f, 0.5f, 1.0f), "No FBX loaded");
        ImGui::TextColored(ImVec4(0.5f, 0.5f, 0.5f, 1.0f), "Select an FBX file and click 'Load Preview'");
        ImGui::EndChild();
    }

    ImGui::Columns(1);

    ImGui::PopStyleVar(3);
    ImGui::End();
}

int RunGUI() {
    if (!glfwInit()) {
        std::cerr << "Failed to initialize GLFW\n";
        return -1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    GLFWwindow* window = glfwCreateWindow(1280, 800, "FBX2Spine Converter", nullptr, nullptr);
    if (!window) {
        std::cerr << "Failed to create GLFW window\n";
        glfwTerminate();
        return -1;
    }

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    if (!gladLoadGL()) {
        std::cerr << "Failed to load OpenGL functions\n";
        glfwTerminate();
        return -1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();

    ImGuiIO& io = ImGui::GetIO();
    ImFont* font = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\msyh.ttc",
        18.0f, nullptr, io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
    if (!font) {
        font = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\simhei.ttf",
            18.0f, nullptr, io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
    }
    if (!font) {
        font = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\simsun.ttc",
            18.0f, nullptr, io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
    }
    if (font) {
        Logger::Instance().Info("Loaded Chinese font for GUI");
    } else {
        Logger::Instance().Warn("Failed to load Chinese font, Chinese text may not display correctly");
    }

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330");

    GUIState state;

    if (!state.previewRenderer.Initialize(512, 512)) {
        Logger::Instance().Error("Failed to initialize PreviewRenderer");
    } else {
        state.previewInitialized = true;
    }

    Logger::Instance().Info("GUI initialized with 3D preview support");
    Logger::Instance().SetOutputFile("FBX2Spine_GUI_debug.log");

    // Optional auto-load of a sample FBX on startup. Only relative paths are
    // probed (resolved against the working directory), so no machine-specific
    // or personal location is baked into the binary.
    const char* sampleCandidates[] = {
        "Standard_Walk.fbx",
        "data/Standard_Walk.fbx",
        "build_test/Standard_Walk.fbx",
        "../build_test/Standard_Walk.fbx",
        "../../build_test/Standard_Walk.fbx",
    };
    std::string autoLoadPath;
    for (const char* candidate : sampleCandidates) {
        if (UnicodePath::FileExists(candidate)) {
            autoLoadPath = candidate;
            break;
        }
    }
    if (!autoLoadPath.empty()) {
        strncpy_s(state.inputFBXPath, autoLoadPath.c_str(), _TRUNCATE);
        state.previewNeedsReload = true;
        Logger::Instance().Info("Auto-loading test FBX: " + autoLoadPath);
    }

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();

        float currentTime = (float)glfwGetTime();
        float deltaTime = currentTime - state.lastFrameTime;
        state.lastFrameTime = currentTime;
        if (deltaTime > 0.1f) deltaTime = 0.1f;

        if (state.previewNeedsReload && strlen(state.inputFBXPath) > 0) {
            std::string fbxPath(state.inputFBXPath);
            if (fbxPath != state.lastLoadedFBXPath) {
                Logger::Instance().Info("Loading FBX for preview: " + fbxPath);
                if (state.previewRenderer.LoadFromFBX(fbxPath)) {
                    state.lastLoadedFBXPath = fbxPath;
                    Logger::Instance().Info("Preview loaded successfully");
                } else {
                    Logger::Instance().Error("Failed to load FBX for preview");
                }

                state.animationStacks.clear();
                state.selectedAnimationIndex = 0;
                state.animationsLoaded = false;
                FBXLoader fbxLoader;
                ConversionError loadErr = fbxLoader.LoadFile(fbxPath);
                if (loadErr.IsSuccess()) {
                    state.animationStacks = fbxLoader.GetAnimationStacks();
                    state.animationsLoaded = true;
                    if (!state.animationStacks.empty()) {
                        Logger::Instance().Info("Found " + std::to_string(state.animationStacks.size()) +
                            " animation stacks in FBX: " + state.animationStacks[0].name);
                    } else {
                        Logger::Instance().Info("No animation stacks found in FBX");
                    }
                } else {
                    Logger::Instance().Warn("Failed to scan animation stacks: " + loadErr.ToString());
                }
            }
            state.previewNeedsReload = false;
        }

        if (state.previewRenderer.HasAnimation()) {
            state.previewRenderer.UpdateAnimation(deltaTime);
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        RenderGUI(state);

        ImGui::Render();
        int display_w, display_h;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glad_glViewport(0, 0, display_w, display_h);
        glad_glClearColor(0.1f, 0.1f, 0.1f, 1.0f);
        glad_glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window);
    }

    state.previewRenderer.Cleanup();

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwTerminate();

    return 0;
}

int main(int argc, char* argv[]) {
    // Headless batch mode: run a conversion directly from the command line
    // using the same default settings as the GUI's Convert button.
    //   FBX2Spine_GUI.exe --batch --input <file.fbx> --output <base> [options]
    // Options: --fps N --yaw D --pitch D --scale F --deform 0|1 --persp 0|1
    if (argc > 1) {
        std::string input, output;
        double fps = 30.0;
        // Default yaw=0 matches the historical conversions users validated
        // (CLI FrontView mode / GUI "Left Side": screen x = -z, view = +X).
        float yaw = 0.0f, pitch = 0.0f, scale = 1.0f;
        bool deform = true, perspective = true;
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            auto next = [&](const char* name) -> std::string {
                if (i + 1 < argc) return argv[++i];
                std::cerr << "Error: " << name << " requires a value\n";
                return "";
            };
            if (arg == "--input") input = next("--input");
            else if (arg == "--output") output = next("--output");
            else if (arg == "--fps") fps = atof(next("--fps").c_str());
            else if (arg == "--yaw") yaw = (float)atof(next("--yaw").c_str());
            else if (arg == "--pitch") pitch = (float)atof(next("--pitch").c_str());
            else if (arg == "--scale") scale = (float)atof(next("--scale").c_str());
            else if (arg == "--deform") deform = atoi(next("--deform").c_str()) != 0;
            else if (arg == "--persp") perspective = atoi(next("--persp").c_str()) != 0;
            else if (arg == "--batch") {} // marker, optional
            else {
                std::cerr << "Unknown argument: " << arg << "\n";
                return 1;
            }
        }
        if (input.empty() || output.empty()) {
            std::cerr << "Usage: FBX2Spine_GUI.exe --batch --input <file.fbx> --output <base>\n";
            std::cerr << "  <base> is a file path WITHOUT extension (e.g. out/dance)\n";
            return 1;
        }

        ConversionConfig config;
        config.inputFBXPath = input;
        config.exportCfg.outputPath = output + ".json";
        config.outputJSONPath = output + ".json";
        config.outputAtlasPath = output + ".atlas";
        config.outputImagePath = output + ".png";
        config.sampleRate = fps;
        config.projection.scaleFactor = scale;
        const float DEG2RAD = 3.14159265f / 180.0f;
        config.projection.mode = ProjectionMode::CustomView;
        config.projection.viewDirX = cosf(pitch * DEG2RAD) * cosf(yaw * DEG2RAD);
        config.projection.viewDirY = sinf(pitch * DEG2RAD);
        config.projection.viewDirZ = cosf(pitch * DEG2RAD) * sinf(yaw * DEG2RAD);
        config.projection.upDirX = 0.0f;
        config.projection.upDirY = 1.0f;
        config.projection.upDirZ = 0.0f;
        config.projection.perspective = perspective;
        config.simplify.positionEpsilon = 0.01f;
        config.simplify.rotationEpsilon = 0.1f;
        config.simplify.scaleEpsilon = 0.001f;
        config.extractTextures = true;
        config.renderSettings.width = 512;
        config.renderSettings.height = 512;
        config.maxTextureSize = 2048;
        config.maxDepthSegments = 4;
        config.enableRootMotionRemoval = true;
        config.backfaceCullThreshold = -0.5f;
        config.enableDeformCorrection = deform;

        std::cout << "Batch conversion: " << input << " -> " << output << "\n";
        std::cout << "  fps=" << fps << " yaw=" << yaw << " pitch=" << pitch
                  << " scale=" << scale << " deform=" << deform
                  << " perspective=" << perspective << "\n";

        ConversionPipeline pipeline;
        pipeline.SetConfig(config);
        ConversionError result = pipeline.Execute();
        if (!result.IsSuccess()) {
            std::cerr << "Conversion failed: " << result.ToString() << "\n";
            return 1;
        }
        std::cout << "Conversion succeeded.\n";
        return 0;
    }

    std::cout << "FBX2Spine GUI Converter v3.1.0\n";
    return RunGUI();
}
