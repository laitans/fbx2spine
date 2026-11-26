#include "ConversionPipeline.h"
#include "ErrorCode.h"
#include "MathUtils.h"
#include "UnicodePath.h"
#include <cmath>
#include <filesystem>
#include <sstream>
#include <iomanip>
#include <limits>

namespace fs = std::filesystem;

#ifdef _WIN32
static fs::path ToFsPath(const std::string& utf8Path) {
    return fs::path(UnicodePath::Utf8ToWide(utf8Path));
}
#else
static fs::path ToFsPath(const std::string& utf8Path) {
    return fs::path(utf8Path);
}
#endif

ConversionPipeline::ConversionPipeline() {
    Logger::Instance().Info("ConversionPipeline initialized");
}

void ConversionPipeline::SetConfig(const ConversionConfig& config) {
    m_config = config;
}

ConversionError ConversionPipeline::Execute() {
    m_progress = 0.0f;
    m_statusMessage = "";

    Logger::Instance().Info("Execute: starting pipeline");

    Logger::Instance().Info("Execute: checking config");
    if (m_config.sampleRate <= 0) {
        return ConversionError(ErrorCode::INVALID_CONFIG,
            ErrorCodeToString(ErrorCode::INVALID_CONFIG), "sampleRate must be > 0");
    }
    if (m_config.projection.scaleFactor <= 0) {
        return ConversionError(ErrorCode::INVALID_CONFIG,
            ErrorCodeToString(ErrorCode::INVALID_CONFIG), "scaleFactor must be > 0");
    }

    Logger::Instance().Info("Execute: creating output directories");
    if (!m_config.exportCfg.outputPath.empty()) {
        fs::path p = ToFsPath(m_config.exportCfg.outputPath);
        auto parent = p.parent_path();
        if (!parent.empty()) {
            fs::create_directories(parent);
        }
    }
    Logger::Instance().Info("Execute: output directories ready");

    m_statusMessage = "Loading FBX file...";
    m_progress = 0.1f;
    Logger::Instance().Info("Execute: loading FBX file: " + m_config.inputFBXPath);
    ConversionError err = m_fbxLoader.LoadFile(m_config.inputFBXPath);
    if (!err.IsSuccess()) return err;
    Logger::Instance().Info("Execute: FBX file loaded");

    m_statusMessage = "Extracting skeleton and animation...";
    m_progress = 0.2f;
    m_fbxLoader.ConvertAxisSystem();
    m_fbxLoader.ConvertUnits();
    Logger::Instance().Info("Execute: axis/units converted");
    err = m_fbxLoader.ExtractSkeleton();
    if (!err.IsSuccess()) return err;
    Logger::Instance().Info("Execute: skeleton extracted");

    m_progress = 0.3f;
    if (!m_config.animationName.empty()) {
        m_fbxLoader.SetActiveAnimationStack(m_config.animationName);
    }
    err = m_fbxLoader.ExtractAnimation(m_config.sampleRate);
    if (!err.IsSuccess()) return err;
    Logger::Instance().Info("Execute: animation extracted");

    m_statusMessage = "Projecting 3D to 2D...";
    m_progress = 0.5f;
    m_skeleton3D = m_fbxLoader.GetSkeletonData();

    // Resolve auto perspective parameters from skeleton bounds.
    // Uses bone world positions across all animation frames: the model center
    // (screen-plane + depth) becomes the perspective anchor so the camera
    // effectively aims at the model, and the camera distance keeps the whole
    // motion range well in front of the near plane.
    if (m_config.projection.perspective && m_config.projection.cameraDistance <= 0.0f) {
        ProjectionAxes tmpAxes = Projector::ComputeProjectionAxes(m_config.projection);
        // camDist==0 disables perspective in ProjectWorldPos, so tmpAxes is
        // safe for computing raw plane/depth positions here.
        float dmin = 0.0f, dmax = 0.0f;
        float xmin = 0.0f, xmax = 0.0f, ymin = 0.0f, ymax = 0.0f;
        bool first = true;
        auto acc = [&](float x, float y, float z) {
            float px = x * tmpAxes.rightX + y * tmpAxes.rightY + z * tmpAxes.rightZ;
            float py = x * tmpAxes.upX + y * tmpAxes.upY + z * tmpAxes.upZ;
            float d = x * tmpAxes.viewX + y * tmpAxes.viewY + z * tmpAxes.viewZ;
            if (first) {
                dmin = dmax = d; xmin = xmax = px; ymin = ymax = py;
                first = false;
                return;
            }
            if (d < dmin) dmin = d;
            if (d > dmax) dmax = d;
            if (px < xmin) xmin = px;
            if (px > xmax) xmax = px;
            if (py < ymin) ymin = py;
            if (py > ymax) ymax = py;
        };
        for (const auto& bone : m_skeleton3D.bones) {
            acc(bone.globalTransform.tx, bone.globalTransform.ty, bone.globalTransform.tz);
            for (const auto& track : bone.tracks) {
                for (const auto& kf : track.keyframes) {
                    acc(kf.worldTx, kf.worldTy, kf.worldTz);
                }
            }
        }
        float radius = (dmax - dmin) * 0.5f;
        if (radius < 1e-6f) radius = 1.0f; // degenerate: fallback
        m_config.projection.cameraDistance = radius * 3.0f;
        m_config.projection.projCenterX = (xmin + xmax) * 0.5f;
        m_config.projection.projCenterY = (ymin + ymax) * 0.5f;
        m_config.projection.projCenterDepth = (dmin + dmax) * 0.5f;
        Logger::Instance().Info("Execute: perspective auto params: camDist=" +
            std::to_string(m_config.projection.cameraDistance) +
            " center=(" + std::to_string(m_config.projection.projCenterX) + "," +
            std::to_string(m_config.projection.projCenterY) + ") depthCenter=" +
            std::to_string(m_config.projection.projCenterDepth) +
            " (depth range [" + std::to_string(dmin) + ", " + std::to_string(dmax) + "])");
        // Diagnostic: dump key bones' plane/depth/persp to trace projection issues
        {
            const char* diagBones[] = { "mixamorig:LeftShoulder", "mixamorig:LeftArm",
                "mixamorig:LeftForeArm", "mixamorig:LeftHand", "mixamorig:Hips",
                "mixamorig:Spine2" };
            ProjectionAxes dbgAxes = Projector::ComputeProjectionAxes(m_config.projection);
            float dbgScale = m_config.projection.scaleFactor;
            for (const char* bn : diagBones) {
                for (const auto& bone : m_skeleton3D.bones) {
                    if (bone.name != bn) continue;
                    float px = bone.globalTransform.tx * dbgAxes.rightX +
                        bone.globalTransform.ty * dbgAxes.rightY +
                        bone.globalTransform.tz * dbgAxes.rightZ;
                    float py = bone.globalTransform.tx * dbgAxes.upX +
                        bone.globalTransform.ty * dbgAxes.upY +
                        bone.globalTransform.tz * dbgAxes.upZ;
                    float d = bone.globalTransform.tx * dbgAxes.viewX +
                        bone.globalTransform.ty * dbgAxes.viewY +
                        bone.globalTransform.tz * dbgAxes.viewZ;
                    float z = dbgAxes.camDist + (d - dbgAxes.centerDepth);
                    float persp = (z > 1e-6f) ? dbgAxes.camDist / z : -1.0f;
                    float ox, oy, od;
                    ProjectWorldPos(bone.globalTransform.tx, bone.globalTransform.ty,
                        bone.globalTransform.tz, dbgAxes, dbgScale, ox, oy, od);
                    Logger::Instance().Info("PerspDiag setup bone=" + bone.name +
                        " pos3d=(" + std::to_string(bone.globalTransform.tx) + "," +
                        std::to_string(bone.globalTransform.ty) + "," +
                        std::to_string(bone.globalTransform.tz) + ")" +
                        " plane=(" + std::to_string(px) + "," + std::to_string(py) + ")" +
                        " depth=" + std::to_string(d) + " z=" + std::to_string(z) +
                        " persp=" + std::to_string(persp) +
                        " out=(" + std::to_string(ox) + "," + std::to_string(oy) + ")");
                    break;
                }
            }
        }
    }

    m_skeleton2D = m_projector.Project(m_skeleton3D, m_config.projection);

    Logger::Instance().Info("2D projection - " + std::to_string(m_skeleton2D.tracks.size()) + " tracks:");
    for (int i = 0; i < std::min(3, static_cast<int>(m_skeleton2D.tracks.size())); ++i) {
        const auto& t = m_skeleton2D.tracks[i];
        Logger::Instance().Info("  '" + t.boneName + "' keyframes=" + std::to_string(t.keyframes.size()));
        if (!t.keyframes.empty()) {
            Logger::Instance().Info("    x=" + std::to_string(t.keyframes[0].transform.x) +
                " y=" + std::to_string(t.keyframes[0].transform.y));
        }
    }

    Logger::Instance().Info("3D data - " + std::to_string(m_skeleton3D.bones.size()) + " bones:");
    for (int i = 0; i < std::min(3, static_cast<int>(m_skeleton3D.bones.size())); ++i) {
        const auto& b = m_skeleton3D.bones[i];
        Logger::Instance().Info("  '" + b.name + "' tracks=" + std::to_string(b.tracks.size()) +
            " localT=(" + std::to_string(b.localTransform.tx) + "," + std::to_string(b.localTransform.ty) + ")");
        if (!b.tracks.empty()) {
            Logger::Instance().Info("    keyframes=" + std::to_string(b.tracks[0].keyframes.size()));
        }
    }

    m_statusMessage = "Retargeting bones...";
    m_progress = 0.6f;

    if (!m_config.mappingFile.empty()) {
        err = m_retargeter.LoadMapping(m_config.mappingFile);
        if (err.IsSuccess()) {
            m_config.retarget.mappings = m_retargeter.GetMappings();
        } else {
            Logger::Instance().Warn("Failed to load mapping file: " + err.ToString());
        }
    }

    bool needRetarget = !m_config.retarget.mappings.empty() || !m_config.retarget.ignoredBones.empty();
    if (needRetarget) {
        m_skeleton2D = m_retargeter.Retarget(m_skeleton2D, m_config.retarget);
    }

    Logger::Instance().Info("After retarget - " + std::to_string(m_skeleton2D.tracks.size()) + " tracks:");
    for (int i = 0; i < std::min(5, static_cast<int>(m_skeleton2D.tracks.size())); ++i) {
        const auto& t = m_skeleton2D.tracks[i];
        Logger::Instance().Info("  '" + t.boneName + "' kf=" + std::to_string(t.keyframes.size()) + " parent='" + t.parentName + "'");
        if (!t.keyframes.empty()) {
            Logger::Instance().Info("    x=" + std::to_string(t.keyframes[0].transform.x) +
                " y=" + std::to_string(t.keyframes[0].transform.y));
        }
    }

    m_statusMessage = "Simplifying keyframes...";
    m_progress = 0.7f;
    Skeleton2DData simplified = m_simplifier.Simplify(m_skeleton2D, m_config.simplify);

    Logger::Instance().Info("After simplify - " + std::to_string(simplified.tracks.size()) + " tracks:");
    for (int i = 0; i < std::min(5, static_cast<int>(simplified.tracks.size())); ++i) {
        const auto& t = simplified.tracks[i];
        Logger::Instance().Info("  '" + t.boneName + "' kf=" + std::to_string(t.keyframes.size()));
        if (!t.keyframes.empty()) {
            Logger::Instance().Info("    x=" + std::to_string(t.keyframes[0].transform.x) +
                " y=" + std::to_string(t.keyframes[0].transform.y));
        }
    }

    m_statusMessage = "Building Spine data...";
    m_progress = 0.8f;
    Logger::Instance().Info("Execute: building Spine data");

    SpineSkeletonData spineData;
    spineData.spineVersion = "4.1";
    m_exporter.BuildSetupPose(simplified, spineData);
    m_exporter.SetFPS(static_cast<float>(m_config.sampleRate));
    Logger::Instance().Info("Execute: setup pose built");

    SpineAnimation anim = BuildAnimationOffsets(simplified);

    // Build deform animation (per-frame mesh vertex offsets)
    // Note: meshDataList is populated later during atlas creation,
    // so we'll add deform tracks after that step

    spineData.animations.push_back(anim);
    Logger::Instance().Info("Execute: animation offsets built");

    if (m_config.extractTextures && !m_config.outputAtlasPath.empty()) {
        m_statusMessage = "Extracting textures and building atlas...";
        m_progress = 0.85f;
        Logger::Instance().Info("Execute: extracting textures and building atlas");

        std::string atlasDir;
        std::string baseName;
#ifdef _WIN32
        fs::path atlasFsPath = ToFsPath(m_config.outputAtlasPath);
        atlasDir = UnicodePath::WideToUtf8(atlasFsPath.parent_path().wstring());
        baseName = UnicodePath::WideToUtf8(atlasFsPath.stem().wstring());
#else
        atlasDir = ToFsPath(m_config.outputAtlasPath).parent_path().string();
        baseName = ToFsPath(m_config.outputAtlasPath).stem().string();
#endif
        if (baseName.empty()) baseName = "sprites";
        if (!atlasDir.empty()) fs::create_directories(ToFsPath(atlasDir));

        int spriteW = m_config.renderSettings.width;
        int spriteH = m_config.renderSettings.height;

        m_atlasExporter.SetBackfaceCullThreshold(-2.0f);  // Disable backface culling: keep all triangles so deform can correctly handle rotation
        m_atlasExporter.SetMaxTextureSize(m_config.maxTextureSize);
        m_atlasExporter.SetMaxDepthSegments(m_config.maxDepthSegments);
        m_atlasExporter.SetDepthBucketSize(m_config.depthBucketSize);

        Logger::Instance().Info("Execute: calling CreateAtlasFromMesh");
        err = m_atlasExporter.CreateAtlasFromMesh(m_config.inputFBXPath, atlasDir, baseName, spriteW, spriteH,
                                                   m_config.projection);
        Logger::Instance().Info("Execute: CreateAtlasFromMesh returned");
        if (err.IsSuccess()) {
            const AtlasData& atlas = m_atlasExporter.GetAtlasData();
            BuildSlotsAndSkins(atlas, simplified, spineData);

            // Build deform animation tracks for each mesh.
            // Deform tracks are per-frame per-vertex correction offsets on top of
            // bone LBS. Without them the runtime plays pure LBS, which suffers
            // the "candy wrapper" effect on twisted joints (shoulders shrink up
            // to ~38% area). Depth-segment attachments (s1..sN) are exported as
            // linked meshes of s0 with "timelines": true, so the deform timeline
            // written for s0 applies to every segment — no per-segment tracks
            // needed, and segment switches keep the deform values (no pops).
            const auto& meshDataList = m_atlasExporter.GetMeshDataList();
            if (!meshDataList.empty() && !spineData.animations.empty()) {
                SpineAnimation& animRef = spineData.animations.back();
                if (m_config.enableDeformCorrection) {
                    for (const auto& meshData : meshDataList) {
                        // Non-primary segments are linked meshes; they inherit
                        // the s0 timeline, so only s0 needs a deform track.
                        if (meshData.segmentCount > 1 && meshData.segmentIndex != 0) {
                            continue;
                        }
                        SpineDeformTrack deformTrack = BuildDeformTrack(meshData, spineData, animRef);
                        if (!deformTrack.keyframes.empty()) {
                            animRef.deform.push_back(deformTrack);
                        }
                    }
                    Logger::Instance().Info("Execute: built " + std::to_string(animRef.deform.size()) + " deform tracks");

                    // Shrink deform data: zero sub-threshold values + drop
                    // temporally redundant keyframes. Dense deform was ~140MB
                    // for a 28s clip; decimation targets ~10-25MB.
                    for (auto& dt : animRef.deform) {
                        DecimateDeformTrack(dt, m_config.deformZeroEpsilon, m_config.deformErrorEpsilon);
                    }
                } else {
                    Logger::Instance().Info("Execute: deform correction disabled (pure LBS); "
                        "use --deform to enable (adds ~10x file size)");
                }

                // Build draw order animation track (per-frame slot reordering)
                animRef.drawOrder = BuildDrawOrderTrack(meshDataList, m_slotOrder);

                // Build attachment timeline for depth-segment switching
                animRef.attachments = BuildAttachmentTimeline(meshDataList);
                if (!animRef.attachments.empty()) {
                    Logger::Instance().Info("Execute: built " + std::to_string(animRef.attachments.size()) +
                        " attachment timeline tracks");
                }
            }

            std::string atlasPath = m_config.outputAtlasPath;
            std::string imagePath = atlas.imagePath.empty() ? baseName + ".png" : atlas.imagePath;
            err = m_atlasExporter.ExportAtlas(atlas, atlasPath, imagePath);
            if (!err.IsSuccess()) {
                Logger::Instance().Warn("Atlas export failed: " + err.ToString());
            }

            spineData.width = static_cast<float>(atlas.width);
            spineData.height = static_cast<float>(atlas.height);
        } else {
            Logger::Instance().Warn("Atlas creation failed: " + err.ToString());
        }
    }

    m_statusMessage = "Exporting to JSON...";
    m_progress = 0.95f;
    err = m_exporter.Export(spineData, m_config.exportCfg.outputPath, m_config.exportCfg);
    if (!err.IsSuccess()) return err;

    m_progress = 1.0f;
    m_statusMessage = "Conversion completed successfully!";
    Logger::Instance().Info("Conversion completed: " + m_config.exportCfg.outputPath);

    return ConversionError();
}

SpineAnimation ConversionPipeline::BuildAnimationOffsets(const Skeleton2DData& skeleton) {
    SpineAnimation anim;
    anim.name = "animation";
    std::ostringstream durOss;
    durOss << std::fixed << std::setprecision(4) << skeleton.duration;
    std::string durStr = durOss.str();
    size_t dot = durStr.find('.');
    if (dot != std::string::npos) {
        size_t lastNonZero = durStr.find_last_not_of('0');
        if (lastNonZero > dot) {
            durStr = durStr.substr(0, lastNonZero + 1);
        } else {
            durStr = durStr.substr(0, dot);
        }
    }
    anim.duration = durStr;

    for (const auto& track : skeleton.tracks) {
        if (track.keyframes.empty()) continue;

        SpineBoneAnimation boneAnim;
        boneAnim.name = track.boneName;
        boneAnim.parent = track.parentName;

        const auto& setupKf = track.keyframes.front();
        float setupX = setupKf.transform.x;
        float setupY = setupKf.transform.y;
        float setupRot = setupKf.transform.rotation;
        float setupActualSX = setupKf.transform.scaleX;
        float setupActualSY = setupKf.transform.scaleY;

        bool hasTranslate = false, hasRotate = false, hasScale = false;
        for (const auto& kf : track.keyframes) {
            float dx = kf.transform.x - setupX;
            float dy = kf.transform.y - setupY;
            float dRot = MathUtils::NormalizeAngle(kf.transform.rotation - setupRot);
            float frameSX = kf.transform.scaleX;
            float frameSY = kf.transform.scaleY;

            if (std::abs(dx) > 0.0001f || std::abs(dy) > 0.0001f) hasTranslate = true;
            if (std::abs(dRot) > 0.0001f) hasRotate = true;
            if (std::abs(frameSX - setupActualSX) > 0.0001f || std::abs(frameSY - setupActualSY) > 0.0001f) hasScale = true;
        }

        for (const auto& kf : track.keyframes) {
            float dx = kf.transform.x - setupX;
            float dy = kf.transform.y - setupY;
            float dRot = MathUtils::NormalizeAngle(kf.transform.rotation - setupRot);
            float frameSX = kf.transform.scaleX;
            float frameSY = kf.transform.scaleY;

            if (hasTranslate) {
                SpineTranslateKeyframe tkf;
                tkf.time = kf.time;
                tkf.x = dx;
                tkf.y = dy;
                boneAnim.translate.push_back(tkf);
            }

            if (hasRotate) {
                SpineRotateKeyframe rkf;
                rkf.time = kf.time;
                rkf.value = dRot;
                boneAnim.rotate.push_back(rkf);
            }

            if (hasScale) {
                SpineScaleKeyframe skf;
                skf.time = kf.time;
                skf.x = (std::abs(setupActualSX) > 0.0001f) ? (frameSX / setupActualSX) : 1.0f;
                skf.y = (std::abs(setupActualSY) > 0.0001f) ? (frameSY / setupActualSY) : 1.0f;
                boneAnim.scale.push_back(skf);
            }
        }

        if (!hasTranslate && !hasRotate && !hasScale) {
            SpineTranslateKeyframe tkf;
            tkf.time = 0.0f;
            tkf.x = 0.0f;
            tkf.y = 0.0f;
            boneAnim.translate.push_back(tkf);
        }

        anim.bones.push_back(boneAnim);
    }

    // Unwrap rotation keyframes to avoid angle wrap issues in Spine runtime.
    // Spine runtime's getCurveValue uses linear interpolation without angle wrap handling,
    // so we must ensure adjacent keyframes have difference < 180 degrees.
    for (auto& boneAnim : anim.bones) {
        auto& rotKfs = boneAnim.rotate;
        if (rotKfs.size() < 2) continue;

        for (size_t i = 1; i < rotKfs.size(); ++i) {
            float delta = rotKfs[i].value - rotKfs[i - 1].value;
            // Normalize delta to [-180, 180] range
            while (delta > 180.0f) {
                rotKfs[i].value -= 360.0f;
                delta -= 360.0f;
            }
            while (delta < -180.0f) {
                rotKfs[i].value += 360.0f;
                delta += 360.0f;
            }
        }
    }

    if (m_config.enableRootMotionRemoval) {
        for (auto& boneAnim : anim.bones) {
            if (!boneAnim.parent.empty() || boneAnim.translate.empty()) continue;

            if (!m_config.rootBoneName.empty() && boneAnim.name != m_config.rootBoneName) continue;

            const auto& firstKf = boneAnim.translate.front();
            const auto& lastKf = boneAnim.translate.back();
            float duration = lastKf.time - firstKf.time;
            if (duration < 0.001f) continue;

            float trendX = (lastKf.x - firstKf.x) / duration;
            float trendY = (lastKf.y - firstKf.y) / duration;

            if (std::abs(trendX) < 0.01f && std::abs(trendY) < 0.01f) continue;

            for (auto& kf : boneAnim.translate) {
                float t = kf.time - firstKf.time;
                kf.x -= trendX * t;
                kf.y -= trendY * t;
            }

            Logger::Instance().Info("Root motion removed from '" + boneAnim.name +
                "': trendX=" + std::to_string(trendX) +
                " trendY=" + std::to_string(trendY) + " over " + std::to_string(duration) + "s");
        }
    } else {
        Logger::Instance().Info("Root motion removal disabled");
    }

    return anim;
}

void ConversionPipeline::BuildSlotsAndSkins(const AtlasData& atlas, const Skeleton2DData& skeleton, const SpineSkeletonData& spineSkeleton) {
    std::vector<SpineSlot> slots;

    const auto& meshDataList = m_atlasExporter.GetMeshDataList();

    std::unordered_map<std::string, int> boneNameToIndex;
    for (size_t i = 0; i < spineSkeleton.bones.size(); ++i) {
        boneNameToIndex[spineSkeleton.bones[i].name] = static_cast<int>(i);
    }

    std::unordered_map<std::string, std::string> fbxBoneToSpineBone;
    for (const auto& bone : spineSkeleton.bones) {
        fbxBoneToSpineBone[bone.name] = bone.name;
    }

    const auto& fbxParentMap = m_atlasExporter.GetBoneParentMap();

    for (const auto& track : skeleton.tracks) {
        if (fbxBoneToSpineBone.find(track.boneName) == fbxBoneToSpineBone.end()) {
            std::string parent = track.parentName;
            while (!parent.empty()) {
                if (boneNameToIndex.find(parent) != boneNameToIndex.end()) {
                    fbxBoneToSpineBone[track.boneName] = parent;
                    break;
                }
                auto pit = fbxParentMap.find(parent);
                if (pit != fbxParentMap.end()) {
                    parent = pit->second;
                } else {
                    break;
                }
            }
            if (fbxBoneToSpineBone.find(track.boneName) == fbxBoneToSpineBone.end()) {
                fbxBoneToSpineBone[track.boneName] = spineSkeleton.bones.empty() ? "" : spineSkeleton.bones[0].name;
            }
        }
    }

    for (const auto& [boneName, parentName] : fbxParentMap) {
        if (fbxBoneToSpineBone.find(boneName) != fbxBoneToSpineBone.end()) continue;
        std::string parent = parentName;
        while (!parent.empty()) {
            if (boneNameToIndex.find(parent) != boneNameToIndex.end()) {
                fbxBoneToSpineBone[boneName] = parent;
                break;
            }
            auto pit = fbxParentMap.find(parent);
            if (pit != fbxParentMap.end()) {
                parent = pit->second;
            } else {
                break;
            }
        }
        if (fbxBoneToSpineBone.find(boneName) == fbxBoneToSpineBone.end()) {
            fbxBoneToSpineBone[boneName] = spineSkeleton.bones.empty() ? "" : spineSkeleton.bones[0].name;
        }
    }

    // Store (slotName, attachment) pairs for skin building.
    // A slot may have multiple attachments when depth-segment switching is used.
    std::vector<std::pair<std::string, SpineAttachment>> slotAttachments;

    if (!meshDataList.empty()) {
        struct BoneWorldTransform {
            float worldX = 0.0f;
            float worldY = 0.0f;
            float worldRotation = 0.0f;
        };
        std::vector<BoneWorldTransform> boneWorldTransforms(spineSkeleton.bones.size());

        for (size_t i = 0; i < spineSkeleton.bones.size(); ++i) {
            const auto& bone = spineSkeleton.bones[i];
            float rotRad = bone.rotation * 3.14159265f / 180.0f;
            if (bone.parent.empty()) {
                boneWorldTransforms[i].worldX = bone.x;
                boneWorldTransforms[i].worldY = bone.y;
                boneWorldTransforms[i].worldRotation = bone.rotation;
            } else {
                int parentIdx = -1;
                for (size_t j = 0; j < i; ++j) {
                    if (spineSkeleton.bones[j].name == bone.parent) {
                        parentIdx = static_cast<int>(j);
                        break;
                    }
                }
                if (parentIdx >= 0) {
                    const auto& pw = boneWorldTransforms[parentIdx];
                    float parentRotRad = pw.worldRotation * 3.14159265f / 180.0f;
                    float cosR = cosf(parentRotRad);
                    float sinR = sinf(parentRotRad);
                    boneWorldTransforms[i].worldX = pw.worldX + cosR * bone.x - sinR * bone.y;
                    boneWorldTransforms[i].worldY = pw.worldY + sinR * bone.x + cosR * bone.y;
                    boneWorldTransforms[i].worldRotation = pw.worldRotation + bone.rotation;
                } else {
                    boneWorldTransforms[i].worldX = bone.x;
                    boneWorldTransforms[i].worldY = bone.y;
                    boneWorldTransforms[i].worldRotation = bone.rotation;
                }
            }
        }

        // Sort mesh parts by animation-averaged depth (back to front) for draw order.
        // Parts with smaller avgDepth (further from camera) are drawn first,
        // parts with larger avgDepth (closer to camera) are drawn last.
        std::vector<MeshData> sortedMeshDataList(meshDataList.begin(), meshDataList.end());
        std::sort(sortedMeshDataList.begin(), sortedMeshDataList.end(),
            [](const MeshData& a, const MeshData& b) { return a.avgDepth < b.avgDepth; });

        // Group segment meshes by baseName. Non-segment meshes (segmentCount==1)
        // are their own group. All segments of the same body part share ONE slot
        // with multiple attachments; an attachment timeline switches between them.
        struct MeshGroup {
            std::string key;                    // baseName or mesh name
            std::vector<size_t> meshIndices;    // indices into sortedMeshDataList
        };
        std::vector<MeshGroup> groups;
        std::unordered_map<std::string, size_t> keyToGroupIdx;
        for (size_t i = 0; i < sortedMeshDataList.size(); ++i) {
            const auto& md = sortedMeshDataList[i];
            std::string key = (md.segmentCount > 1 && !md.baseName.empty()) ? md.baseName : md.name;
            auto it = keyToGroupIdx.find(key);
            if (it == keyToGroupIdx.end()) {
                keyToGroupIdx[key] = groups.size();
                groups.push_back({key, {i}});
            } else {
                groups[it->second].meshIndices.push_back(i);
            }
        }

        for (const auto& group : groups) {
            const auto& firstMesh = sortedMeshDataList[group.meshIndices[0]];
            std::string slotName = group.key + "_slot";
            std::string primaryBoneName;
            // Use dominant bone of this part for slot binding (instead of root bone)
            if (!firstMesh.dominantBone.empty()) {
                auto it = fbxBoneToSpineBone.find(firstMesh.dominantBone);
                if (it != fbxBoneToSpineBone.end()) {
                    primaryBoneName = it->second;
                }
            }
            if (primaryBoneName.empty() && !spineSkeleton.bones.empty()) {
                primaryBoneName = spineSkeleton.bones[0].name;
            }

            // Find segment 0's attachment name for slot setup pose.
            // For non-segment meshes, use the mesh name directly.
            std::string setupAttName = firstMesh.name;
            for (size_t idx : group.meshIndices) {
                if (sortedMeshDataList[idx].segmentIndex == 0) {
                    setupAttName = sortedMeshDataList[idx].name;
                    break;
                }
            }

            SpineSlot slot;
            slot.name = slotName;
            slot.bone = primaryBoneName;
            slot.attachment = setupAttName;
            slot.color = "FFFFFFFF";
            slots.push_back(slot);

            // Create one attachment per mesh in the group.
            // For segment meshes, each has a unique name (e.g. "head_s0", "head_s1")
            // but shares the same texture path.
            for (size_t midx : group.meshIndices) {
                const auto& meshData = sortedMeshDataList[midx];

                SpineAttachment att;
                att.name = meshData.name;
                att.type = "mesh";
                att.path = meshData.textureName.empty() ? meshData.name : meshData.textureName;
                att.width = static_cast<float>(atlas.width);
                att.height = static_cast<float>(atlas.height);

                // Log mesh vertex binding diagnostic for first few vertices
                int loggedVerts = 0;
                for (const auto& mv : meshData.vertices) {
                    MeshVertex spineVertex;
                    for (const auto& bw : mv.boneWeights) {
                        std::string spineBoneName = bw.boneName;
                        auto mappingIt = fbxBoneToSpineBone.find(bw.boneName);
                        if (mappingIt != fbxBoneToSpineBone.end()) {
                            spineBoneName = mappingIt->second;
                        } else {
                            spineBoneName = spineSkeleton.bones.empty() ? "" : spineSkeleton.bones[0].name;
                        }
                        auto it = boneNameToIndex.find(spineBoneName);
                        int spineBoneIdx = (it != boneNameToIndex.end()) ? it->second : 0;

                        const auto& bwt = boneWorldTransforms[spineBoneIdx];
                        ProjectionAxes projAxes = Projector::ComputeProjectionAxes(m_config.projection);
                        float vwX, vwY, vwDepth;
                        ProjectWorldPos(bw.worldX, bw.worldY, bw.worldZ, projAxes,
                                        m_config.projection.scaleFactor, vwX, vwY, vwDepth);
                        float dx = vwX - bwt.worldX;
                        float dy = vwY - bwt.worldY;
                        float negRotRad = -bwt.worldRotation * 3.14159265f / 180.0f;
                        float cosR = cosf(negRotRad);
                        float sinR = sinf(negRotRad);
                        float localX = cosR * dx - sinR * dy;
                        float localY = sinR * dx + cosR * dy;

                        // Log first 3 vertices with their bone bindings
                        if (loggedVerts < 3) {
                            Logger::Instance().Info("  MESH_VERT uv=(" + std::to_string(mv.u) + "," + std::to_string(mv.v) +
                                ") bone='" + bw.boneName + "'->'" + spineBoneName + "' w=" + std::to_string(bw.weight) +
                                " 3DworldPos=(" + std::to_string(bw.worldX) + "," + std::to_string(bw.worldY) + "," + std::to_string(bw.worldZ) + ")" +
                                " 2DprojPos=(" + std::to_string(vwX) + "," + std::to_string(vwY) + ")" +
                                " bone2DworldPos=(" + std::to_string(bwt.worldX) + "," + std::to_string(bwt.worldY) + ")" +
                                " bone2DworldRot=" + std::to_string(bwt.worldRotation) +
                                " localOffset=(" + std::to_string(localX) + "," + std::to_string(localY) + ")");
                        }

                        MeshWeight mw;
                        mw.boneIndex = spineBoneIdx;
                        mw.weight = bw.weight;
                        mw.x = localX;
                        mw.y = localY;
                        spineVertex.weights.push_back(mw);
                    }
                    if (spineVertex.weights.empty()) {
                        MeshWeight mw;
                        mw.boneIndex = 0;
                        mw.weight = 1.0f;
                        mw.x = mv.x;
                        mw.y = mv.y;
                        spineVertex.weights.push_back(mw);
                    }
                    att.vertices.push_back(spineVertex);
                    att.uvs.push_back(mv.u);
                    att.uvs.push_back(mv.v);
                    loggedVerts++;
                }

                att.triangles = meshData.triangles;
                att.hull = static_cast<int>(meshData.vertices.size());

                // Depth-segment attachments (s1..sN) export as linked meshes of s0:
                // vertices/UVs/weights are shared, deform timeline is inherited via
                // the "timelines" flag, and only the triangle order differs
                // (carried in a custom "triangles" field for the viewer to restore).
                if (meshData.segmentCount > 1 && meshData.segmentIndex != 0 && !setupAttName.empty()) {
                    att.linkedMeshParent = setupAttName;
                    // Linked meshes carry the FRONT-FACING-ONLY list as their custom
                    // "triangles" field: slot draw order is serial, so a back-layer
                    // triangle of this slot would paint over front faces of slots
                    // drawn later (cross-slot color blocks, t=10.3-10.67 Samba).
                    if (!meshData.renderTriangles.empty()) {
                        att.triangles = meshData.renderTriangles;
                    }
                } else {
                    // s0 keeps the full list in the standard "triangles" field
                    // (standard runtimes inherit it; behavior unchanged) and also
                    // exposes the front-only list via "renderTriangles".
                    att.renderTriangles = meshData.renderTriangles;
                }

                slotAttachments.push_back({slotName, att});
            }
        }
    } else {
        for (size_t i = 0; i < atlas.regions.size() && i < skeleton.tracks.size(); ++i) {
            const auto& region = atlas.regions[i];
            const auto& track = skeleton.tracks[i];

            SpineSlot slot;
            slot.name = track.boneName + "_slot";
            slot.bone = track.boneName;
            slot.attachment = region.name;
            slot.color = "FFFFFFFF";
            slots.push_back(slot);

            SpineAttachment att;
            att.name = region.name;
            att.type = "region";
            att.width = static_cast<float>(region.width);
            att.height = static_cast<float>(region.height);
            att.scaleX = 1.0f;
            att.scaleY = 1.0f;
            slotAttachments.push_back({slot.name, att});
        }
    }

    m_exporter.SetSlots(slots);

    // Save setup-pose slot order for draw order animation
    m_slotOrder.clear();
    for (const auto& slot : slots) {
        m_slotOrder.push_back(slot.name);
    }

    if (!slotAttachments.empty()) {
        SpineSkin defaultSkin;
        defaultSkin.name = "default";
        for (auto& [slotName, att] : slotAttachments) {
            defaultSkin.attachments.push_back({slotName, std::move(att)});
        }
        m_exporter.SetSkins({defaultSkin});
    }
}

ConversionError ConversionPipeline::ExecuteImageExport() {
    m_progress = 0.0f;
    m_statusMessage = "";

    m_statusMessage = "Extracting textures from FBX...";
    m_progress = 0.2f;

    std::string outputDir = m_config.outputImagePath.substr(0, m_config.outputImagePath.find_last_of("/\\"));
    fs::create_directories(ToFsPath(outputDir));

    ConversionError err = m_imageExporter.ExtractTextures(m_config.inputFBXPath, outputDir);
    if (!err.IsSuccess()) {
        Logger::Instance().Warn("Texture extraction failed: " + err.ToString());
    }

    const auto& textures = m_imageExporter.GetExtractedTextures();
    if (!textures.empty() && !m_config.outputImagePath.empty()) {
        m_statusMessage = "Generating sprite sheet...";
        m_progress = 0.5f;
        err = m_imageExporter.GenerateSpriteSheet(textures, m_config.outputImagePath, 512, 512);
        if (!err.IsSuccess()) {
            Logger::Instance().Warn("Sprite sheet generation failed: " + err.ToString());
        }
    }

    if (m_config.renderMesh && !m_config.outputImagePath.empty()) {
        m_statusMessage = "Rendering mesh to image...";
        m_progress = 0.7f;
        err = m_imageExporter.RenderMeshToImage(m_config.inputFBXPath, m_config.outputImagePath, m_config.renderSettings);
        if (!err.IsSuccess()) {
            Logger::Instance().Warn("Mesh rendering failed: " + err.ToString());
        }
    }

    m_progress = 1.0f;
    m_statusMessage = "Image export completed!";
    Logger::Instance().Info("Image export completed");

    return ConversionError();
}

const std::vector<AnimationStackInfo>& ConversionPipeline::GetAnimationStacks() const {
    return m_skeleton3D.animationStacks;
}

const std::vector<std::string>& ConversionPipeline::GetLogs() const {
    return Logger::Instance().GetLogs();
}

void ConversionPipeline::DecimateDeformTrack(SpineDeformTrack& track, float zeroEps, float errorEps) {
    if (track.keyframes.empty()) return;

    // 1) Zero out sub-threshold values (sub-pixel corrections)
    size_t total = 0, zeroed = 0;
    for (auto& kf : track.keyframes) {
        for (auto& v : kf.vertices) {
            ++total;
            if (std::fabs(v) < zeroEps) {
                v = 0.0f;
                ++zeroed;
            }
        }
    }

    // 2) Temporal decimation with error bound: greedily skip keyframes whose
    // values stay within errorEps of linear interpolation between anchors.
    const auto& keys = track.keyframes;
    if (keys.size() > 2) {
        std::vector<SpineDeformKeyframe> out;
        out.reserve(keys.size() / 4);
        out.push_back(keys.front());
        size_t anchor = 0;
        while (anchor + 1 < keys.size()) {
            size_t best = anchor + 1;
            for (size_t e = anchor + 2; e < keys.size(); ++e) {
                float t0 = keys[anchor].time, t1 = keys[e].time;
                bool ok = true;
                for (size_t f = anchor + 1; f < e && ok; ++f) {
                    float s = (t1 > t0) ? (keys[f].time - t0) / (t1 - t0) : 0.0f;
                    const auto& A = keys[anchor].vertices;
                    const auto& B = keys[e].vertices;
                    const auto& F = keys[f].vertices;
                    size_t n = std::min(A.size(), std::min(B.size(), F.size()));
                    for (size_t i = 0; i < n; ++i) {
                        float interp = A[i] + s * (B[i] - A[i]);
                        if (std::fabs(interp - F[i]) > errorEps) {
                            ok = false;
                            break;
                        }
                    }
                }
                if (!ok) break;
                best = e;
            }
            out.push_back(keys[best]);
            anchor = best;
        }
        Logger::Instance().Info("DecimateDeformTrack: '" + track.attachmentName + "' " +
            std::to_string(keys.size()) + " -> " + std::to_string(out.size()) +
            " keys, zeroed " + std::to_string(zeroed * 100 / std::max<size_t>(total, 1)) +
            "% values (zeroEps=" + std::to_string(zeroEps) + ", errEps=" + std::to_string(errorEps) + ")");
        track.keyframes = std::move(out);
    } else {
        Logger::Instance().Info("DecimateDeformTrack: '" + track.attachmentName +
            "' kept " + std::to_string(keys.size()) + " keys, zeroed " +
            std::to_string(zeroed * 100 / std::max<size_t>(total, 1)) + "% values");
    }
}

SpineDeformTrack ConversionPipeline::BuildDeformTrack(
    const MeshData& meshData,
    const SpineSkeletonData& spineSkeleton,
    const SpineAnimation& spineAnim) {

    SpineDeformTrack track;
    track.skinName = "default";
    // For segment meshes, all segments share one slot (keyed by baseName).
    // For non-segment meshes, the slot is keyed by the mesh name.
    track.slotName = (meshData.segmentCount > 1 && !meshData.baseName.empty())
        ? meshData.baseName + "_slot"
        : meshData.name + "_slot";
    track.attachmentName = meshData.name;

    if (spineSkeleton.bones.empty()) {
        Logger::Instance().Info("BuildDeformTrack: no Spine bones, skipping deform");
        return track;
    }

    // --- Build Spine bone name to index map ---
    std::unordered_map<std::string, int> spineBoneNameToIndex;
    for (size_t i = 0; i < spineSkeleton.bones.size(); ++i) {
        spineBoneNameToIndex[spineSkeleton.bones[i].name] = static_cast<int>(i);
    }

    // --- Build fbxBoneToSpineBone mapping (same logic as BuildSlotsAndSkins) ---
    std::unordered_map<std::string, std::string> fbxBoneToSpineBone;
    for (const auto& bone : spineSkeleton.bones) {
        fbxBoneToSpineBone[bone.name] = bone.name;
    }

    const auto& fbxParentMap = m_atlasExporter.GetBoneParentMap();

    // Map 3D bones not in Spine skeleton to nearest Spine ancestor
    for (const auto& bone3d : m_skeleton3D.bones) {
        if (fbxBoneToSpineBone.find(bone3d.name) == fbxBoneToSpineBone.end()) {
            std::string parent = bone3d.parentName;
            while (!parent.empty()) {
                if (spineBoneNameToIndex.find(parent) != spineBoneNameToIndex.end()) {
                    fbxBoneToSpineBone[bone3d.name] = parent;
                    break;
                }
                auto pit = fbxParentMap.find(parent);
                if (pit != fbxParentMap.end()) {
                    parent = pit->second;
                } else {
                    break;
                }
            }
            if (fbxBoneToSpineBone.find(bone3d.name) == fbxBoneToSpineBone.end()) {
                fbxBoneToSpineBone[bone3d.name] = spineSkeleton.bones[0].name;
            }
        }
    }

    // Also map bones from fbxParentMap that aren't covered yet
    for (const auto& [boneName, parentName] : fbxParentMap) {
        if (fbxBoneToSpineBone.find(boneName) != fbxBoneToSpineBone.end()) continue;
        std::string parent = parentName;
        while (!parent.empty()) {
            if (spineBoneNameToIndex.find(parent) != spineBoneNameToIndex.end()) {
                fbxBoneToSpineBone[boneName] = parent;
                break;
            }
            auto pit = fbxParentMap.find(parent);
            if (pit != fbxParentMap.end()) {
                parent = pit->second;
            } else {
                break;
            }
        }
        if (fbxBoneToSpineBone.find(boneName) == fbxBoneToSpineBone.end()) {
            fbxBoneToSpineBone[boneName] = spineSkeleton.bones[0].name;
        }
    }

    // --- Compute Spine bone setup world transforms (same as BuildSlotsAndSkins) ---
    // Must match Spine runtime: worldX = parentWorldX + cos(parentWorldRot) * x * parentWorldScaleX - sin(parentWorldRot) * y * parentWorldScaleY
    struct Bone2DWT { float worldX = 0, worldY = 0, worldRot = 0, worldScaleX = 1, worldScaleY = 1; };
    std::vector<Bone2DWT> spineSetupWorld(spineSkeleton.bones.size());
    for (size_t i = 0; i < spineSkeleton.bones.size(); ++i) {
        const auto& bone = spineSkeleton.bones[i];
        if (bone.parent.empty()) {
            spineSetupWorld[i].worldX = bone.x;
            spineSetupWorld[i].worldY = bone.y;
            spineSetupWorld[i].worldRot = bone.rotation;
            spineSetupWorld[i].worldScaleX = bone.scaleX;
            spineSetupWorld[i].worldScaleY = bone.scaleY;
        } else {
            int parentIdx = -1;
            for (size_t j = 0; j < i; ++j) {
                if (spineSkeleton.bones[j].name == bone.parent) {
                    parentIdx = static_cast<int>(j);
                    break;
                }
            }
            if (parentIdx >= 0) {
                const auto& pw = spineSetupWorld[parentIdx];
                float parentRotRad = pw.worldRot * 3.14159265f / 180.0f;
                float cosR = cosf(parentRotRad), sinR = sinf(parentRotRad);
                spineSetupWorld[i].worldX = pw.worldX + cosR * bone.x * pw.worldScaleX - sinR * bone.y * pw.worldScaleY;
                spineSetupWorld[i].worldY = pw.worldY + sinR * bone.x * pw.worldScaleX + cosR * bone.y * pw.worldScaleY;
                spineSetupWorld[i].worldRot = pw.worldRot + bone.rotation;
                spineSetupWorld[i].worldScaleX = pw.worldScaleX * bone.scaleX;
                spineSetupWorld[i].worldScaleY = pw.worldScaleY * bone.scaleY;
            } else {
                spineSetupWorld[i].worldX = bone.x;
                spineSetupWorld[i].worldY = bone.y;
                spineSetupWorld[i].worldRot = bone.rotation;
                spineSetupWorld[i].worldScaleX = bone.scaleX;
                spineSetupWorld[i].worldScaleY = bone.scaleY;
            }
        }
    }

    // --- Build Spine bone animation lookup ---
    std::unordered_map<std::string, const SpineBoneAnimation*> spineBoneAnimMap;
    for (const auto& boneAnim : spineAnim.bones) {
        spineBoneAnimMap[boneAnim.name] = &boneAnim;
    }

    // --- Interpolation helpers for Spine animation keyframes ---
    auto interpTranslate = [](const std::vector<SpineTranslateKeyframe>& kfs, float time) -> std::pair<float, float> {
        if (kfs.empty()) return {0.0f, 0.0f};
        if (time <= kfs.front().time) return {kfs.front().x, kfs.front().y};
        if (time >= kfs.back().time) return {kfs.back().x, kfs.back().y};
        for (size_t i = 0; i + 1 < kfs.size(); ++i) {
            if (time >= kfs[i].time && time <= kfs[i + 1].time) {
                float denom = kfs[i + 1].time - kfs[i].time;
                float t = (denom > 0.0001f) ? (time - kfs[i].time) / denom : 0.0f;
                return {kfs[i].x + t * (kfs[i + 1].x - kfs[i].x),
                        kfs[i].y + t * (kfs[i + 1].y - kfs[i].y)};
            }
        }
        return {kfs.back().x, kfs.back().y};
    };

    auto interpRotate = [](const std::vector<SpineRotateKeyframe>& kfs, float time) -> float {
        if (kfs.empty()) return 0.0f;
        if (time <= kfs.front().time) return kfs.front().value;
        if (time >= kfs.back().time) return kfs.back().value;
        for (size_t i = 0; i + 1 < kfs.size(); ++i) {
            if (time >= kfs[i].time && time <= kfs[i + 1].time) {
                float denom = kfs[i + 1].time - kfs[i].time;
                float t = (denom > 0.0001f) ? (time - kfs[i].time) / denom : 0.0f;
                float v0 = kfs[i].value;
                float v1 = kfs[i + 1].value;
                // Handle angle wrap: use shortest path interpolation
                // This matches Spine runtime behavior for rotation keyframes
                float delta = v1 - v0;
                while (delta > 180.0f) delta -= 360.0f;
                while (delta < -180.0f) delta += 360.0f;
                return v0 + t * delta;
            }
        }
        return kfs.back().value;
    };

    auto interpScale = [](const std::vector<SpineScaleKeyframe>& kfs, float time) -> std::pair<float, float> {
        if (kfs.empty()) return {1.0f, 1.0f};
        if (time <= kfs.front().time) return {kfs.front().x, kfs.front().y};
        if (time >= kfs.back().time) return {kfs.back().x, kfs.back().y};
        for (size_t i = 0; i + 1 < kfs.size(); ++i) {
            if (time >= kfs[i].time && time <= kfs[i + 1].time) {
                float denom = kfs[i + 1].time - kfs[i].time;
                float t = (denom > 0.0001f) ? (time - kfs[i].time) / denom : 0.0f;
                return {kfs[i].x + t * (kfs[i + 1].x - kfs[i].x),
                        kfs[i].y + t * (kfs[i + 1].y - kfs[i].y)};
            }
        }
        return {kfs.back().x, kfs.back().y};
    };

    // --- Compute Spine bone animated world transforms at a given time ---
    // This replicates exactly what the Spine runtime does
    auto computeSpineAnimWorld = [&](float time) -> std::vector<Bone2DWT> {
        std::vector<Bone2DWT> world(spineSkeleton.bones.size());
        for (size_t i = 0; i < spineSkeleton.bones.size(); ++i) {
            const auto& setup = spineSkeleton.bones[i];

            // Get animation offsets (relative to setup pose)
            float dx = 0, dy = 0, dRot = 0, sx = 1, sy = 1;
            auto animIt = spineBoneAnimMap.find(setup.name);
            if (animIt != spineBoneAnimMap.end()) {
                const auto* boneAnim = animIt->second;
                auto [tx, ty] = interpTranslate(boneAnim->translate, time);
                dx = tx; dy = ty;
                dRot = interpRotate(boneAnim->rotate, time);
                auto [scx, scy] = interpScale(boneAnim->scale, time);
                sx = scx; sy = scy;
            }

            // Animated local transform = setup + offset
            float localX = setup.x + dx;
            float localY = setup.y + dy;
            float localRot = setup.rotation + dRot;
            float localScaleX = setup.scaleX * sx;
            float localScaleY = setup.scaleY * sy;

            // Compute world transform from local + parent world
            // Must match Spine runtime: worldX = parentWorldX + cos(parentWorldRot) * localX * parentWorldScaleX - sin(parentWorldRot) * localY * parentWorldScaleY
            if (setup.parent.empty()) {
                world[i].worldX = localX;
                world[i].worldY = localY;
                world[i].worldRot = localRot;
                world[i].worldScaleX = localScaleX;
                world[i].worldScaleY = localScaleY;
            } else {
                int parentIdx = -1;
                for (size_t j = 0; j < i; ++j) {
                    if (spineSkeleton.bones[j].name == setup.parent) {
                        parentIdx = static_cast<int>(j);
                        break;
                    }
                }
                if (parentIdx >= 0) {
                    const auto& pw = world[parentIdx];
                    float parentRotRad = pw.worldRot * 3.14159265f / 180.0f;
                    float cosR = cosf(parentRotRad), sinR = sinf(parentRotRad);
                    world[i].worldX = pw.worldX + cosR * localX * pw.worldScaleX - sinR * localY * pw.worldScaleY;
                    world[i].worldY = pw.worldY + sinR * localX * pw.worldScaleX + cosR * localY * pw.worldScaleY;
                    world[i].worldRot = pw.worldRot + localRot;
                    world[i].worldScaleX = pw.worldScaleX * localScaleX;
                    world[i].worldScaleY = pw.worldScaleY * localScaleY;
                } else {
                    world[i].worldX = localX;
                    world[i].worldY = localY;
                    world[i].worldRot = localRot;
                    world[i].worldScaleX = localScaleX;
                    world[i].worldScaleY = localScaleY;
                }
            }
        }
        return world;
    };

    // --- Compute setup pose vertex positions in Spine bone-local space ---
    // Must match exactly what BuildSlotsAndSkins computes
    ProjectionAxes projAxes = Projector::ComputeProjectionAxes(m_config.projection);
    float scaleFactor = m_config.projection.scaleFactor;

    struct VBL { float x, y; };
    std::vector<std::vector<VBL>> setupLocal; // [vertexIdx][boneWeightIdx]
    for (const auto& mv : meshData.vertices) {
        std::vector<VBL> vertLocals;
        for (const auto& bw : mv.boneWeights) {
            // Map FBX bone name to Spine bone name (same as BuildSlotsAndSkins)
            std::string spineBoneName = bw.boneName;
            auto mappingIt = fbxBoneToSpineBone.find(bw.boneName);
            if (mappingIt != fbxBoneToSpineBone.end()) {
                spineBoneName = mappingIt->second;
            } else {
                spineBoneName = spineSkeleton.bones[0].name;
            }

            auto it = spineBoneNameToIndex.find(spineBoneName);
            if (it == spineBoneNameToIndex.end()) {
                vertLocals.push_back({0, 0});
                continue;
            }
            int spineBoneIdx = it->second;
            const auto& bwt = spineSetupWorld[spineBoneIdx];

            float vwX, vwY, vwDepth;
            ProjectWorldPos(bw.worldX, bw.worldY, bw.worldZ, projAxes, scaleFactor, vwX, vwY, vwDepth);
            float dx = vwX - bwt.worldX;
            float dy = vwY - bwt.worldY;
            float negRotRad = -bwt.worldRot * 3.14159265f / 180.0f;
            float cosR = cosf(negRotRad), sinR = sinf(negRotRad);
            vertLocals.push_back({cosR * dx - sinR * dy, sinR * dx + cosR * dy});
        }
        if (vertLocals.empty()) {
            vertLocals.push_back({0, 0});
        }
        setupLocal.push_back(vertLocals);
    }

    // --- Determine animation frame times from 3D animation ---
    int numAnimFrames = 0;
    for (const auto& bone : m_skeleton3D.bones) {
        if (!bone.tracks.empty() && !bone.tracks[0].keyframes.empty()) {
            numAnimFrames = static_cast<int>(bone.tracks[0].keyframes.size());
            break;
        }
    }
    if (numAnimFrames == 0) {
        Logger::Instance().Info("BuildDeformTrack: no animation frames, skipping deform");
        return track;
    }

    Logger::Instance().Info("BuildDeformTrack: mesh='" + meshData.name +
        "' vertices=" + std::to_string(meshData.vertices.size()) +
        " spineBones=" + std::to_string(spineSkeleton.bones.size()) +
        " frames=" + std::to_string(numAnimFrames));

    // Log fbxBoneToSpineBone mapping for debugging
    int mappedCount = 0;
    for (const auto& [fbxName, spineName] : fbxBoneToSpineBone) {
        if (fbxName != spineName) {
            if (mappedCount < 10) {
                Logger::Instance().Info("BuildDeformTrack: bone mapping '" + fbxName + "' -> '" + spineName + "'");
            }
            mappedCount++;
        }
    }
    if (mappedCount > 0) {
        Logger::Instance().Info("BuildDeformTrack: total " + std::to_string(mappedCount) + " FBX bones mapped to different Spine bones");
    }

    // --- For each animation frame ---
    // Use pre-computed skinned positions from SpineAtlasExporter (correct FBX LBS with full matrices)
    for (size_t frameIdx = 0; frameIdx < meshData.animatedPositions.size(); ++frameIdx) {
        SpineDeformKeyframe dkf;
        dkf.time = meshData.animatedPositions[frameIdx].time;

        // Compute Spine bone animated world transforms (same as Spine runtime)
        std::vector<Bone2DWT> spineAnimWorld = computeSpineAnimWorld(dkf.time);

        const auto& framePos = meshData.animatedPositions[frameIdx];

        // --- Step 1: Compute desired 2D positions for all vertices ---
        std::vector<float> desiredXs(meshData.vertices.size());
        std::vector<float> desiredYs(meshData.vertices.size());
        for (size_t vi = 0; vi < meshData.vertices.size(); ++vi) {
            float px = framePos.positions[vi * 3];
            float py = framePos.positions[vi * 3 + 1];
            float pz = framePos.positions[vi * 3 + 2];
            float desiredDepth;
            ProjectWorldPos(px, py, pz, projAxes, scaleFactor, desiredXs[vi], desiredYs[vi], desiredDepth);
        }

        // --- Step 2: Compute deform offsets using desired positions ---
        // New approach: deform only compensates the difference between desiredWorldPos and LBS pos
        // deform[i] = inverse(boneWorldMatrix[i]) * (desiredWorldPos - lbsPos)
        // This gives much smaller deform values because LBS pos is already close to desired pos
        bool hasAnyOffset = false;

        for (size_t vi = 0; vi < meshData.vertices.size(); ++vi) {
            float desiredX = desiredXs[vi];
            float desiredY = desiredYs[vi];

            const auto& mv = meshData.vertices[vi];

            // For each bone influence, compute deform offset in Spine bone-local space
            if (mv.boneWeights.empty()) {
                const auto& abwt = spineAnimWorld[0];
                // LBS pos = boneWorldMatrix * setupLocal
                float lbsX = abwt.worldX + cosf(abwt.worldRot * 3.14159265f / 180.0f) * setupLocal[vi][0].x
                                          - sinf(abwt.worldRot * 3.14159265f / 180.0f) * setupLocal[vi][0].y;
                float lbsY = abwt.worldY + sinf(abwt.worldRot * 3.14159265f / 180.0f) * setupLocal[vi][0].x
                                          + cosf(abwt.worldRot * 3.14159265f / 180.0f) * setupLocal[vi][0].y;
                // delta = desiredWorldPos - lbsPos
                float deltaX = desiredX - lbsX;
                float deltaY = desiredY - lbsY;
                // deform = inverse(boneWorldMatrix) * delta
                float negRotRad = -abwt.worldRot * 3.14159265f / 180.0f;
                float cosR = cosf(negRotRad), sinR = sinf(negRotRad);
                float deformX = cosR * deltaX - sinR * deltaY;
                float deformY = sinR * deltaX + cosR * deltaY;
                dkf.vertices.push_back(deformX);
                dkf.vertices.push_back(deformY);
                if (std::abs(deformX) > 0.01f || std::abs(deformY) > 0.01f) hasAnyOffset = true;
            } else {
                // Compute LBS position: lbsPos = sum(weight[i] * boneWorldMatrix[i] * setupLocal[i])
                float lbsX = 0.0f, lbsY = 0.0f;
                float weightSum = 0.0f;
                for (size_t bi = 0; bi < mv.boneWeights.size(); ++bi) {
                    const auto& bw = mv.boneWeights[bi];

                    // Map FBX bone name to Spine bone name (same as BuildSlotsAndSkins)
                    std::string spineBoneName = bw.boneName;
                    auto mappingIt = fbxBoneToSpineBone.find(bw.boneName);
                    if (mappingIt != fbxBoneToSpineBone.end()) {
                        spineBoneName = mappingIt->second;
                    } else {
                        spineBoneName = spineSkeleton.bones[0].name;
                    }

                    auto it = spineBoneNameToIndex.find(spineBoneName);
                    if (it == spineBoneNameToIndex.end()) {
                        continue;
                    }
                    int spineBoneIdx = it->second;
                    const auto& abwt = spineAnimWorld[spineBoneIdx];

                    // boneWorldMatrix * setupLocal = rotate(setupLocal) + translate
                    float rotRad = abwt.worldRot * 3.14159265f / 180.0f;
                    float cosR = cosf(rotRad), sinR = sinf(rotRad);
                    float boneLocalX = cosR * setupLocal[vi][bi].x - sinR * setupLocal[vi][bi].y;
                    float boneLocalY = sinR * setupLocal[vi][bi].x + cosR * setupLocal[vi][bi].y;
                    lbsX += bw.weight * (abwt.worldX + boneLocalX);
                    lbsY += bw.weight * (abwt.worldY + boneLocalY);
                    weightSum += bw.weight;
                }

                // Normalize LBS pos if weights don't sum to 1
                if (weightSum > 0.0001f && std::abs(weightSum - 1.0f) > 0.001f) {
                    lbsX /= weightSum;
                    lbsY /= weightSum;
                }

                // delta = desiredWorldPos - lbsPos
                float deltaX = desiredX - lbsX;
                float deltaY = desiredY - lbsY;

                // For each bone, deform = inverse(boneWorldMatrix) * delta
                for (size_t bi = 0; bi < mv.boneWeights.size(); ++bi) {
                    const auto& bw = mv.boneWeights[bi];

                    // Skip small-weight bones: their deform values are huge (due to large bone rotation)
                    // but have minimal impact on final position (weight * deform ≈ 0).
                    // Setting deform=0 for them eliminates frame-to-frame jitter and numerical instability.
                    if (bw.weight < 0.01f) {
                        dkf.vertices.push_back(0.0f);
                        dkf.vertices.push_back(0.0f);
                        continue;
                    }

                    // Map FBX bone name to Spine bone name (same as BuildSlotsAndSkins)
                    std::string spineBoneName = bw.boneName;
                    auto mappingIt = fbxBoneToSpineBone.find(bw.boneName);
                    if (mappingIt != fbxBoneToSpineBone.end()) {
                        spineBoneName = mappingIt->second;
                    } else {
                        spineBoneName = spineSkeleton.bones[0].name;
                    }

                    auto it = spineBoneNameToIndex.find(spineBoneName);
                    if (it == spineBoneNameToIndex.end()) {
                        dkf.vertices.push_back(0.0f);
                        dkf.vertices.push_back(0.0f);
                        continue;
                    }
                    int spineBoneIdx = it->second;
                    const auto& abwt = spineAnimWorld[spineBoneIdx];

                    // deform = inverse(boneWorldMatrix) * delta
                    float negRotRad = -abwt.worldRot * 3.14159265f / 180.0f;
                    float cosR = cosf(negRotRad), sinR = sinf(negRotRad);
                    float deformX = cosR * deltaX - sinR * deltaY;
                    float deformY = sinR * deltaX + cosR * deltaY;

                    dkf.vertices.push_back(deformX);
                    dkf.vertices.push_back(deformY);

                    if (std::abs(deformX) > 0.01f || std::abs(deformY) > 0.01f) hasAnyOffset = true;
                }
            }
        }

        if (hasAnyOffset) {
            track.keyframes.push_back(dkf);
        }

        // Log first few vertex deform values at time=0 for verification
        if (frameIdx == 0 && !dkf.vertices.empty()) {
            int logCount = std::min(static_cast<int>(meshData.vertices.size()), 3);
            int offset = 0;
            for (int li = 0; li < logCount && offset < static_cast<int>(dkf.vertices.size()); ++li) {
                int bwCount = std::max(1, static_cast<int>(meshData.vertices[li].boneWeights.size()));
                std::string deformStr;
                for (int bi = 0; bi < bwCount && offset + 1 < static_cast<int>(dkf.vertices.size()); ++bi) {
                    if (bi > 0) deformStr += ", ";
                    deformStr += "(" + std::to_string(dkf.vertices[offset]) + "," + std::to_string(dkf.vertices[offset + 1]) + ")";
                    offset += 2;
                }
                Logger::Instance().Info("BuildDeformTrack: time=0 vertex[" + std::to_string(li) + "] deform offsets: " + deformStr);
            }
        }
    }

    Logger::Instance().Info("BuildDeformTrack: generated " + std::to_string(track.keyframes.size()) +
        " deform keyframes for mesh '" + meshData.name + "'");

    return track;
}

std::vector<SpineDrawOrderKeyframe> ConversionPipeline::BuildDrawOrderTrack(
    const std::vector<MeshData>& meshDataList,
    const std::vector<std::string>& slotOrder) {

    std::vector<SpineDrawOrderKeyframe> drawOrderTrack;

    if (meshDataList.empty() || slotOrder.empty()) {
        return drawOrderTrack;
    }

    // Build slot name -> meshData index mapping.
    // For segment meshes, all segments share one slot (keyed by baseName).
    // We use the first segment's index as representative for depth calculation
    // (all segments have the same vertices/animatedPositions, so same depth).
    std::unordered_map<std::string, size_t> slotNameToMeshIdx;
    for (size_t i = 0; i < meshDataList.size(); ++i) {
        const auto& md = meshDataList[i];
        std::string slotName = (md.segmentCount > 1 && !md.baseName.empty())
            ? md.baseName + "_slot"
            : md.name + "_slot";
        // Only store the first segment's index (all segments have same depth)
        if (slotNameToMeshIdx.find(slotName) == slotNameToMeshIdx.end()) {
            slotNameToMeshIdx[slotName] = i;
        }
    }

    // Build setup-pose order: meshData indices in slot order
    std::vector<size_t> setupOrder;
    for (const auto& slotName : slotOrder) {
        auto it = slotNameToMeshIdx.find(slotName);
        if (it != slotNameToMeshIdx.end()) {
            setupOrder.push_back(it->second);
        }
    }

    if (setupOrder.empty()) {
        return drawOrderTrack;
    }

    ProjectionAxes axes = Projector::ComputeProjectionAxes(m_config.projection);

    // Determine frame count from first mesh with animation data
    size_t frameCount = 0;
    for (size_t meshIdx : setupOrder) {
        if (meshIdx < meshDataList.size()) {
            frameCount = std::max(frameCount, meshDataList[meshIdx].animatedPositions.size());
        }
    }

    if (frameCount == 0) {
        Logger::Instance().Info("BuildDrawOrderTrack: no animation frames, skipping");
        return drawOrderTrack;
    }

    Logger::Instance().Info("BuildDrawOrderTrack: " + std::to_string(setupOrder.size()) +
        " slots, " + std::to_string(frameCount) + " frames");

    // Hysteresis threshold: two slots only swap their draw order when their
    // average depths differ by more than this margin. Without it, near-tied
    // slots (e.g. arm vs head at grazing angles) flip-flop every frame,
    // producing visible popping/flicker at frame switches.
    // Computed as 2% of the overall depth range at frame 0.
    float depthRange = 1.0f;
    {
        float minD = std::numeric_limits<float>::max();
        float maxD = std::numeric_limits<float>::lowest();
        for (size_t meshIdx : setupOrder) {
            if (meshIdx >= meshDataList.size() || meshDataList[meshIdx].animatedPositions.empty()) continue;
            const auto& framePos = meshDataList[meshIdx].animatedPositions[0];
            size_t vertCount = framePos.positions.size() / 3;
            for (size_t vi = 0; vi < vertCount; ++vi) {
                float d = framePos.positions[vi * 3]     * axes.viewX +
                          framePos.positions[vi * 3 + 1] * axes.viewY +
                          framePos.positions[vi * 3 + 2] * axes.viewZ;
                minD = std::min(minD, d);
                maxD = std::max(maxD, d);
            }
        }
        if (maxD > minD) depthRange = maxD - minD;
    }
    const float hysteresis = depthRange * 0.02f;

    // Previous frame's draw order (list of setupOrder indices, back-to-front).
    // Initialized to the plain depth-sorted order of frame 0.
    std::vector<size_t> prevOrder;

    // For each frame, compute per-mesh average depth and sort slots accordingly
    for (size_t frameIdx = 0; frameIdx < frameCount; ++frameIdx) {
        SpineDrawOrderKeyframe kf;

        // Get frame time from first available mesh
        for (size_t meshIdx : setupOrder) {
            if (meshIdx < meshDataList.size() && frameIdx < meshDataList[meshIdx].animatedPositions.size()) {
                kf.time = meshDataList[meshIdx].animatedPositions[frameIdx].time;
                break;
            }
        }

        // Compute average depth of each mesh in this frame
        // pair: (setupOrder index, depth)
        std::vector<std::pair<size_t, float>> meshDepths;
        meshDepths.reserve(setupOrder.size());
        for (size_t i = 0; i < setupOrder.size(); ++i) {
            size_t meshIdx = setupOrder[i];
            if (meshIdx >= meshDataList.size() || frameIdx >= meshDataList[meshIdx].animatedPositions.size()) {
                // No data for this frame; use avgDepth as fallback
                meshDepths.push_back({i, meshDataList[meshIdx].avgDepth});
                continue;
            }

            const auto& framePos = meshDataList[meshIdx].animatedPositions[frameIdx];
            size_t vertCount = framePos.positions.size() / 3;
            if (vertCount == 0) {
                meshDepths.push_back({i, 0.0f});
                continue;
            }
            double depthSum = 0.0;
            for (size_t vi = 0; vi < vertCount; ++vi) {
                depthSum += framePos.positions[vi * 3]     * axes.viewX +
                            framePos.positions[vi * 3 + 1] * axes.viewY +
                            framePos.positions[vi * 3 + 2] * axes.viewZ;
            }
            float avgDepth = static_cast<float>(depthSum / static_cast<double>(vertCount));
            meshDepths.push_back({i, avgDepth});
        }

        // Sort by depth (back to front: smaller depth = further = drawn first).
        // With hysteresis: start from the previous frame's order and only swap
        // adjacent slots when their depth gap exceeds the hysteresis margin.
        // This preserves a stable order across frames (no flip-flop flicker)
        // while still tracking real depth crossings.
        std::vector<size_t> order(setupOrder.size());
        std::vector<float> depths(setupOrder.size(), 0.0f);
        for (size_t i = 0; i < setupOrder.size(); ++i) {
            order[i] = meshDepths[i].first;
            depths[i] = meshDepths[i].second;
        }
        if (prevOrder.empty()) {
            // Frame 0: plain depth sort (depths[] is indexed by setupOrder index)
            std::sort(order.begin(), order.end(),
                [&depths](size_t a, size_t b) {
                    return depths[a] < depths[b];
                });
        } else {
            order = prevOrder;
            bool swapped = true;
            int guard = 0;
            while (swapped && guard < 64) {
                swapped = false;
                ++guard;
                for (size_t i = 0; i + 1 < order.size(); ++i) {
                    size_t a = order[i];      // drawn earlier (should be further)
                    size_t b = order[i + 1];  // drawn later (should be nearer)
                    if (depths[a] > depths[b] + hysteresis) {
                        std::swap(order[i], order[i + 1]);
                        swapped = true;
                    }
                }
            }
        }
        prevOrder = order;

        // Compute offsets relative to setup pose.
        // order[j] is the setupOrder index now at position j.
        // Its setup position was order[j], so offset = j - setupIdx.
        for (size_t j = 0; j < order.size(); ++j) {
            size_t setupIdx = order[j];
            int offset = static_cast<int>(j) - static_cast<int>(setupIdx);
            if (offset != 0) {
                SpineDrawOrderOffset drawOffset;
                drawOffset.slotName = slotOrder[setupIdx];
                drawOffset.offset = offset;
                kf.offsets.push_back(drawOffset);
            }
        }

        // CRITICAL: Spine runtime expects offsets to be in setup-pose slot order.
        // The runtime iterates offsets and tracks originalIndex; if offsets are out
        // of order, originalIndex can pass beyond a later slot's index, causing an
        // infinite loop and "Invalid array length" error. Sort by setup index.
        std::sort(kf.offsets.begin(), kf.offsets.end(),
            [&slotOrder](const SpineDrawOrderOffset& a, const SpineDrawOrderOffset& b) {
                size_t aIdx = 0, bIdx = 0;
                for (size_t i = 0; i < slotOrder.size(); ++i) {
                    if (slotOrder[i] == a.slotName) aIdx = i;
                    if (slotOrder[i] == b.slotName) bIdx = i;
                }
                return aIdx < bIdx;
            });

        drawOrderTrack.push_back(std::move(kf));
    }

    // Log summary
    int framesWithOffsets = 0;
    for (const auto& kf : drawOrderTrack) {
        if (!kf.offsets.empty()) framesWithOffsets++;
    }
    Logger::Instance().Info("BuildDrawOrderTrack: generated " + std::to_string(drawOrderTrack.size()) +
        " keyframes, " + std::to_string(framesWithOffsets) + " with draw order changes");

    return drawOrderTrack;
}

std::vector<SpineAttachmentTrack> ConversionPipeline::BuildAttachmentTimeline(
    const std::vector<MeshData>& meshDataList) {

    std::vector<SpineAttachmentTrack> tracks;

    // Group segment meshes by baseName
    std::unordered_map<std::string, std::vector<const MeshData*>> baseNameToSegments;
    for (const auto& md : meshDataList) {
        if (md.segmentCount > 1 && !md.baseName.empty()) {
            baseNameToSegments[md.baseName].push_back(&md);
        }
    }

    for (const auto& [baseName, segs] : baseNameToSegments) {
        if (segs.empty()) continue;

        // Sort segments by segmentIndex
        std::vector<const MeshData*> sortedSegs = segs;
        std::sort(sortedSegs.begin(), sortedSegs.end(),
            [](const MeshData* a, const MeshData* b) { return a->segmentIndex < b->segmentIndex; });

        SpineAttachmentTrack track;
        track.skinName = "default";
        track.slotName = baseName + "_slot";
        track.setupAttachmentName = sortedSegs[0]->name;

        // Create keyframes. For cluster-based segments (assignedTimes set), one
        // keyframe per assigned animation time — multiple frame ranges can reuse
        // the same attachment (order clustering). For legacy span segments, one
        // keyframe at each segment start.
        // Times come from the FIRST segment's animatedPositions: non-primary
        // spans clear their copy (linked meshes share s0's deform), but all
        // spans of a part share the same frame timeline.
        const auto* firstSeg = sortedSegs[0];
        bool hasAssigned = false;
        for (const auto* seg : sortedSegs) {
            if (!seg->assignedTimes.empty()) { hasAssigned = true; break; }
        }
        if (hasAssigned) {
            std::vector<std::pair<float, std::string>> keys;
            for (const auto* seg : sortedSegs) {
                for (float t : seg->assignedTimes) {
                    keys.push_back({ t, seg->name });
                }
            }
            std::stable_sort(keys.begin(), keys.end(),
                [](const auto& a, const auto& b) { return a.first < b.first; });
            std::string lastName;
            for (const auto& [t, name] : keys) {
                if (name == lastName) continue;  // consecutive same attachment: redundant key
                SpineAttachmentKeyframe kf;
                kf.time = t;
                kf.attachmentName = name;
                track.keyframes.push_back(kf);
                lastName = name;
            }
        } else {
            for (size_t i = 0; i < sortedSegs.size(); ++i) {
                const auto* seg = sortedSegs[i];

                SpineAttachmentKeyframe kf;
                // Time = start of this segment's frame range
                int startFrame = seg->segmentStartFrame;
                if (startFrame >= 0 && startFrame < static_cast<int>(firstSeg->animatedPositions.size())) {
                    kf.time = firstSeg->animatedPositions[startFrame].time;
                } else {
                    kf.time = 0.0f;
                }
                kf.attachmentName = seg->name;
                track.keyframes.push_back(kf);
            }
        }

        Logger::Instance().Info("BuildAttachmentTimeline: slot='" + track.slotName +
            "' " + std::to_string(sortedSegs.size()) + " segments, " +
            std::to_string(track.keyframes.size()) + " keyframes");

        tracks.push_back(std::move(track));
    }

    return tracks;
}
