#include "ConversionPipeline.h"
#include "Logger.h"
#include "ErrorCode.h"
#include "UnicodePath.h"
#include <iostream>
#include <string>
#include <vector>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

void PrintHelp() {
    std::cout << "FBX2Spine CLI Converter v3.1.0\n";
    std::cout << "Usage: FBX2Spine_CLI [options]\n\n";
    std::cout << "Options:\n";
    std::cout << "  Animation Options:\n";
    std::cout << "    --input <path>         Input FBX file path (required)\n";
    std::cout << "    --output <path>        Output base path (required, no extension)\n";
    std::cout << "                            Generates: <path>.json, <path>.atlas, <path>.png\n";
    std::cout << "    --mapping <path>       Bone mapping file (optional)\n";
    std::cout << "    --fps <rate>           Animation sample rate (default: 30)\n";
    std::cout << "    --animation <name|idx> Animation to export (default: first)\n";
    std::cout << "                           Use --list-animations to see available options\n";
    std::cout << "    --list-animations      List all animation stacks in the FBX file\n";
    std::cout << "    --scale <factor>       Scale factor for position (default: 1.0)\n";
    std::cout << "    --epsilon <value>      Keyframe simplification threshold (default: 0.01)\n";
    std::cout << "    --front                Front view projection (default)\n";
    std::cout << "    --side                 Side view projection (left side)\n";
    std::cout << "    --yaw <degrees>        Camera yaw angle 0-360 (0=left, 90=front, 180=right, 270=back)\n";
    std::cout << "    --pitch <degrees>      Camera pitch angle -89 to 89\n";
    std::cout << "    --preset <name>        Camera preset: front, left, back, right, 3q-fl, 3q-fr\n";
    std::cout << "    --flip-x               Flip X axis\n";
    std::cout << "    --flip-y               Flip Y axis\n";
    std::cout << "\n";
    std::cout << "  Image & Atlas Options:\n";
    std::cout << "    --width <pixels>       Sprite width (default: 512)\n";
    std::cout << "    --height <pixels>      Sprite height (default: 512)\n";
    std::cout << "    --no-textures          Don't extract textures or generate atlas\n";
    std::cout << "    --texture-size <px>    Max texture size in atlas (default: 2048, 0 = original)\n";
    std::cout << "\n";
    std::cout << "  Advanced Options:\n";
    std::cout << "    --backface-cull <val>  Backface culling threshold (default: -0.5)\n";
    std::cout << "                           Lower = more aggressive culling. 0 = disabled\n";
    std::cout << "    --max-depth-segments <n>  Max depth segments per mesh (default: 4)\n";
    std::cout << "                           Each segment duplicates vertices/uvs in the JSON,\n";
    std::cout << "                           so file size scales with this. More = fewer color-block\n";
    std::cout << "                           artifacts on rotating parts. 1 = disable segmentation\n";
    std::cout << "    --no-root-motion       Disable automatic root motion removal\n";
    std::cout << "    --deform               Enable free-form deform correction tracks\n";
    std::cout << "                           (default: off; off = pure LBS, ~10x smaller JSON)\n";
    std::cout << "    --root-bone <name>     Specify root bone name for motion removal\n";
    std::cout << "                           (default: auto-detect first root bone)\n";
    std::cout << "\n";
    std::cout << "  General Options:\n";
    std::cout << "    --log <path>           Log output file (optional)\n";
    std::cout << "    --log-level <level>    Log level: DEBUG, INFO, WARN, ERROR (default: INFO)\n";
    std::cout << "    --help                 Show this help message\n";
    std::cout << "\n";
    std::cout << "Examples:\n";
    std::cout << "  FBX2Spine_CLI --input model.fbx --output output/dance\n";
    std::cout << "    -> output/dance.json, output/dance.atlas, output/dance.png\n";
    std::cout << "  FBX2Spine_CLI --input model.fbx --output output/dance --width 256 --height 256\n";
}

bool ParseArgs(int argc, char* argv[], ConversionConfig& config) {
    config.sampleRate = 30.0;
    config.projection.scaleFactor = 1.0f;
    config.projection.mode = ProjectionMode::FrontView;
    config.projection.flipX = false;
    config.projection.flipY = false;
    config.simplify.positionEpsilon = 0.01f;
    config.simplify.rotationEpsilon = 0.1f;
    config.simplify.scaleEpsilon = 0.001f;
    config.extractTextures = true;
    config.renderMesh = false;
    config.generateSpriteSheet = false;
    config.renderSettings.width = 512;
    config.renderSettings.height = 512;
    config.renderSettings.frameCount = 1;
    config.renderSettings.fps = 30;
    config.renderSettings.scale = 1.0f;

    std::string outputBasePath;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];

        if (arg == "--help") {
            PrintHelp();
            return false;
        }
        else if (arg == "--input" && i + 1 < argc) {
            config.inputFBXPath = argv[++i];
        }
        else if (arg == "--output" && i + 1 < argc) {
            outputBasePath = argv[++i];
        }
        else if (arg == "--mapping" && i + 1 < argc) {
            config.mappingFile = argv[++i];
        }
        else if (arg == "--fps" && i + 1 < argc) {
            try {
                config.sampleRate = std::stod(argv[++i]);
            } catch (...) {
                std::cerr << "Error: Invalid fps value\n";
                return false;
            }
        }
        else if (arg == "--animation" && i + 1 < argc) {
            std::string animArg = argv[++i];
            bool isIndex = true;
            for (char c : animArg) { if (!std::isdigit(static_cast<unsigned char>(c))) { isIndex = false; break; } }
            if (isIndex && !animArg.empty()) {
                int idx = std::stoi(animArg);
                FBXLoader loader;
                ConversionError loadErr = loader.LoadFile(config.inputFBXPath);
                if (loadErr.IsSuccess()) {
                    auto stacks = loader.GetAnimationStacks();
                    if (idx >= 0 && idx < static_cast<int>(stacks.size())) {
                        config.animationName = stacks[idx].name;
                    } else {
                        std::cerr << "Error: Animation index " << idx << " out of range (0-" << (stacks.size() - 1) << ")\n";
                        return false;
                    }
                }
            } else {
                config.animationName = animArg;
            }
        }
        else if (arg == "--list-animations") {
            if (!config.inputFBXPath.empty()) {
                FBXLoader loader;
                ConversionError loadErr = loader.LoadFile(config.inputFBXPath);
                if (loadErr.IsSuccess()) {
                    auto stacks = loader.GetAnimationStacks();
                    std::cout << "\nAvailable animation stacks in: " << config.inputFBXPath << "\n";
                    if (stacks.empty()) {
                        std::cout << "  (none)\n";
                    } else {
                        for (size_t i = 0; i < stacks.size(); ++i) {
                            std::cout << "  [" << i << "] " << stacks[i].name
                                      << "  (" << stacks[i].duration << "s, "
                                      << stacks[i].startTime << "-" << stacks[i].stopTime << "s)\n";
                        }
                    }
                } else {
                    std::cerr << "Error: Failed to load FBX file to list animations: " << loadErr.ToString() << "\n";
                }
            } else {
                std::cerr << "Error: --list-animations requires --input to be specified\n";
            }
            return false;
        }
        else if (arg == "--scale" && i + 1 < argc) {
            try {
                config.projection.scaleFactor = std::stof(argv[++i]);
            } catch (...) {
                std::cerr << "Error: Invalid scale value\n";
                return false;
            }
        }
        else if (arg == "--epsilon" && i + 1 < argc) {
            try {
                float eps = std::stof(argv[++i]);
                config.simplify.positionEpsilon = eps;
                config.simplify.rotationEpsilon = eps * 10.0f;
                config.simplify.scaleEpsilon = eps * 0.1f;
            } catch (...) {
                std::cerr << "Error: Invalid epsilon value\n";
                return false;
            }
        }
        else if (arg == "--width" && i + 1 < argc) {
            try {
                config.renderSettings.width = std::stoi(argv[++i]);
            } catch (...) {
                std::cerr << "Error: Invalid width value\n";
                return false;
            }
        }
        else if (arg == "--texture-size" && i + 1 < argc) {
            try {
                config.maxTextureSize = std::stoi(argv[++i]);
            } catch (...) {
                std::cerr << "Error: Invalid texture-size value\n";
                return false;
            }
        }
        else if (arg == "--height" && i + 1 < argc) {
            try {
                config.renderSettings.height = std::stoi(argv[++i]);
            } catch (...) {
                std::cerr << "Error: Invalid height value\n";
                return false;
            }
        }
        else if (arg == "--front") {
            config.projection.mode = ProjectionMode::FrontView;
        }
        else if (arg == "--side") {
            config.projection.mode = ProjectionMode::SideView;
        }
        else if (arg == "--yaw" && i + 1 < argc) {
            try {
                float yaw = std::stof(argv[++i]);
                float pitch = 0.0f;
                if (config.projection.mode == ProjectionMode::CustomView) {
                    pitch = asinf(config.projection.viewDirY) * 180.0f / 3.14159265f;
                }
                config.projection.mode = ProjectionMode::CustomView;
                float yawRad = yaw * 3.14159265f / 180.0f;
                float pitchRad = pitch * 3.14159265f / 180.0f;
                config.projection.viewDirX = cosf(pitchRad) * cosf(yawRad);
                config.projection.viewDirY = sinf(pitchRad);
                config.projection.viewDirZ = cosf(pitchRad) * sinf(yawRad);
                config.projection.upDirX = 0.0f;
                config.projection.upDirY = 1.0f;
                config.projection.upDirZ = 0.0f;
            } catch (...) {
                std::cerr << "Error: Invalid yaw value\n";
                return false;
            }
        }
        else if (arg == "--pitch" && i + 1 < argc) {
            try {
                float pitch = std::stof(argv[++i]);
                float yaw = 0.0f;
                if (config.projection.mode == ProjectionMode::CustomView) {
                    yaw = atan2f(config.projection.viewDirZ, config.projection.viewDirX) * 180.0f / 3.14159265f;
                    if (yaw < 0) yaw += 360.0f;
                }
                config.projection.mode = ProjectionMode::CustomView;
                float yawRad = yaw * 3.14159265f / 180.0f;
                float pitchRad = pitch * 3.14159265f / 180.0f;
                config.projection.viewDirX = cosf(pitchRad) * cosf(yawRad);
                config.projection.viewDirY = sinf(pitchRad);
                config.projection.viewDirZ = cosf(pitchRad) * sinf(yawRad);
                config.projection.upDirX = 0.0f;
                config.projection.upDirY = 1.0f;
                config.projection.upDirZ = 0.0f;
            } catch (...) {
                std::cerr << "Error: Invalid pitch value\n";
                return false;
            }
        }
        else if (arg == "--preset" && i + 1 < argc) {
            std::string preset = argv[++i];
            if (preset == "front") {
                config.projection.mode = ProjectionMode::FrontView;
            } else if (preset == "left") {
                config.projection.mode = ProjectionMode::SideView;
            } else if (preset == "back") {
                config.projection.mode = ProjectionMode::CustomView;
                config.projection.viewDirX = -1; config.projection.viewDirY = 0; config.projection.viewDirZ = 0;
                config.projection.upDirX = 0; config.projection.upDirY = 1; config.projection.upDirZ = 0;
            } else if (preset == "right") {
                config.projection.mode = ProjectionMode::CustomView;
                config.projection.viewDirX = 0; config.projection.viewDirY = 0; config.projection.viewDirZ = -1;
                config.projection.upDirX = 0; config.projection.upDirY = 1; config.projection.upDirZ = 0;
            } else if (preset == "3q-fl") {
                config.projection.mode = ProjectionMode::CustomView;
                float a = 0.7071f;
                config.projection.viewDirX = a; config.projection.viewDirY = 0; config.projection.viewDirZ = a;
                config.projection.upDirX = 0; config.projection.upDirY = 1; config.projection.upDirZ = 0;
            } else if (preset == "3q-fr") {
                config.projection.mode = ProjectionMode::CustomView;
                float a = 0.7071f;
                config.projection.viewDirX = a; config.projection.viewDirY = 0; config.projection.viewDirZ = -a;
                config.projection.upDirX = 0; config.projection.upDirY = 1; config.projection.upDirZ = 0;
            } else {
                std::cerr << "Error: Unknown preset '" << preset << "'\n";
                return false;
            }
        }
        else if (arg == "--flip-x") {
            config.projection.flipX = true;
        }
        else if (arg == "--flip-y") {
            config.projection.flipY = true;
        }
        else if (arg == "--no-textures") {
            config.extractTextures = false;
        }
        else if (arg == "--backface-cull" && i + 1 < argc) {
            try {
                config.backfaceCullThreshold = std::stof(argv[++i]);
            } catch (...) {
                std::cerr << "Error: Invalid backface-cull value\n";
                return false;
            }
        }
        else if (arg == "--max-depth-segments" && i + 1 < argc) {
            try {
                int n = std::stoi(argv[++i]);
                if (n < 1) n = 1;
                config.maxDepthSegments = n;
            } catch (...) {
                std::cerr << "Error: Invalid max-depth-segments value\n";
                return false;
            }
        }
        else if (arg == "--no-root-motion") {
            config.enableRootMotionRemoval = false;
        }
        else if (arg == "--deform") {
            config.enableDeformCorrection = true;
        }
        else if (arg == "--root-bone" && i + 1 < argc) {
            config.rootBoneName = argv[++i];
        }
        else if (arg == "--log" && i + 1 < argc) {
            Logger::Instance().SetOutputFile(argv[++i]);
        }
        else if (arg == "--log-level" && i + 1 < argc) {
            std::string level = argv[++i];
            if (level == "DEBUG") Logger::Instance().SetLevel(LogLevel::DEBUG);
            else if (level == "INFO") Logger::Instance().SetLevel(LogLevel::INFO);
            else if (level == "WARN") Logger::Instance().SetLevel(LogLevel::WARN);
            else if (level == "ERROR") Logger::Instance().SetLevel(LogLevel::ERROR);
        }
    }

    if (config.inputFBXPath.empty() || outputBasePath.empty()) {
        std::cerr << "Error: --input and --output are required\n";
        return false;
    }

    config.exportCfg.outputPath = outputBasePath + ".json";
    config.outputJSONPath = outputBasePath + ".json";
    config.outputAtlasPath = outputBasePath + ".atlas";
    config.outputImagePath = outputBasePath + ".png";

    return true;
}

#ifdef _WIN32
int wmain(int argc, wchar_t* wargv[]) {
    std::vector<std::string> utf8Args;
    utf8Args.reserve(argc);
    for (int i = 0; i < argc; ++i) {
        utf8Args.push_back(UnicodePath::WideToUtf8(wargv[i]));
    }
    std::vector<char*> argv(argc);
    for (int i = 0; i < argc; ++i) {
        argv[i] = utf8Args[i].data();
    }
#else
int main(int argc, char* argv[]) {
#endif
    std::cout << "FBX2Spine CLI Converter v3.1.0\n\n";

    ConversionConfig config;
    if (!ParseArgs(argc, argv.data(), config)) {
        return 1;
    }

    config.exportCfg.positionPrecision = 2;
    config.exportCfg.rotationPrecision = 2;
    config.exportCfg.scalePrecision = 3;
    config.exportCfg.timePrecision = 4;

    ConversionPipeline pipeline;
    pipeline.SetConfig(config);

    std::cout << "Input:  " << config.inputFBXPath << "\n";
    std::cout << "Output: " << config.outputJSONPath << "\n";
    std::cout << "        " << config.outputAtlasPath << "\n";
    std::cout << "        " << config.outputImagePath << "\n";
    std::cout << "FPS:    " << config.sampleRate << "\n";
    std::cout << "Anim:   " << (config.animationName.empty() ? "(first)" : config.animationName) << "\n";
    std::cout << "Root:   " << (config.enableRootMotionRemoval ?
        (config.rootBoneName.empty() ? "auto" : config.rootBoneName) : "disabled") << "\n";
    std::cout << "Cull:   " << config.backfaceCullThreshold << "\n\n";

    std::cout << "Converting...\n";
    ConversionError result = pipeline.Execute();

    if (!result.IsSuccess()) {
        std::cerr << "\nError: " << result.ToString() << "\n";
        return 1;
    }

    std::cout << "\nConversion completed successfully!\n";
    std::cout << "  JSON:  " << config.outputJSONPath << "\n";
    if (config.extractTextures) {
        std::cout << "  Atlas: " << config.outputAtlasPath << "\n";
        std::cout << "  Image: " << config.outputImagePath << "\n";
    }
    std::cout << "\nThese files can be directly loaded by Spine runtime in WeChat Mini Games.\n";
    return 0;
#ifdef _WIN32
}
#else
}
#endif
