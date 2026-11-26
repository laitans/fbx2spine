#pragma once

#include "AnimationData.h"
#include "FBXLoader.h"
#include "Projector.h"
#include "Retargeter.h"
#include "KeyframeSimplifier.h"
#include "SpineExporter.h"
#include "ImageExporter.h"
#include "SpineAtlasExporter.h"
#include "Logger.h"

struct ConversionConfig {
    std::string inputFBXPath;
    std::string outputJSONPath;
    std::string outputImagePath;
    std::string outputAtlasPath;
    std::string mappingFile;
    std::string animationName;
    double sampleRate = 30.0;
    bool enableRootMotionRemoval = true;
    std::string rootBoneName;
    float backfaceCullThreshold = -0.5f;
    ProjectionConfig projection;
    RetargetConfig retarget;
    SimplifyConfig simplify;
    ExportConfig exportCfg;
    MeshRenderSettings renderSettings;
    bool extractTextures = true;
    bool renderMesh = false;
    bool generateSpriteSheet = false;
    // Free-form deform correction tracks (per-frame per-vertex offsets on top of
    // bone LBS). These dominate the output file size (>90%: ~140MB for a 28s
    // clip at 30fps) while only ever affecting segment-0 attachments — a tiny
    // fraction of the timeline. Pure LBS is visually equivalent in practice,
    // so this is OFF by default. Enable only if you see shape deviations.
    bool enableDeformCorrection = false;
    // Max texture dimension packed into the atlas PNG (0 = keep original size).
    // Mixamo textures are 4096x4096 (~24MB PNG); 2048 gives ~6MB with no
    // visible quality loss at typical display sizes. Default 2048.
    int maxTextureSize = 2048;
    // Max depth segments per body-part mesh. Each segment becomes an independent
    // mesh attachment (duplicating vertices/uvs), so JSON size scales with this.
    // More segments = better depth ordering (fewer color-block artifacts) but a
    // bigger file. Default 4; set 1 to disable segmentation, higher (e.g. 28) if
    // you see color blocks on rotating parts.
    int maxDepthSegments = 4;
    // Deform track size controls. Deform data dominates the JSON (~140MB dense
    // for a 28s clip). Two knobs keep it compact with no visible quality loss:
    // - deformZeroEpsilon: per-value zero threshold (spine units; values below
    //   this are sub-pixel corrections and are dropped).
    // - deformErrorEpsilon: temporal decimation error bound (spine units);
    //   keyframes whose values are within this of linear interpolation between
    //   their neighbours are removed.
    float deformZeroEpsilon = 2.0f;
    float deformErrorEpsilon = 3.0f;
    // Depth bucketing for triangle-order ranking (spine units). Triangles whose
    // depth difference is below this are treated as tied, so their relative
    // order stops flipping frame-to-frame — that churn was creating ~1 unique
    // triangle order per frame (~37MB of segment data for a 28s clip). 2 units
    // is sub-pixel at typical display sizes, so real occlusions still order
    // correctly while noise-level ties stabilize.
    float depthBucketSize = 2.0f;
};

class ConversionPipeline {
public:
    ConversionPipeline();

    void SetConfig(const ConversionConfig& config);
    const ConversionConfig& GetConfig() const { return m_config; }

    ConversionError Execute();
    ConversionError ExecuteImageExport();
    float GetProgress() const { return m_progress; }
    const std::string& GetStatusMessage() const { return m_statusMessage; }
    const std::vector<std::string>& GetLogs() const;
    const std::vector<AnimationStackInfo>& GetAnimationStacks() const;

private:
    ConversionConfig m_config;
    FBXLoader m_fbxLoader;
    Projector m_projector;
    Retargeter m_retargeter;
    KeyframeSimplifier m_simplifier;
    SpineExporter m_exporter;
    ImageExporter m_imageExporter;
    SpineAtlasExporter m_atlasExporter;

    Skeleton3DData m_skeleton3D;
    Skeleton2DData m_skeleton2D;
    SpineSkeletonData m_spineData;
    std::vector<std::string> m_slotOrder; // setup-pose slot order (by avgDepth)

    float m_progress = 0.0f;
    std::string m_statusMessage;

    void BuildSlotsAndSkins(const AtlasData& atlas, const Skeleton2DData& skeleton, const SpineSkeletonData& spineSkeleton);
    SpineAnimation BuildAnimationOffsets(const Skeleton2DData& skeleton);
    SpineDeformTrack BuildDeformTrack(const MeshData& meshData,
                                       const SpineSkeletonData& spineSkeleton,
                                       const SpineAnimation& spineAnim);
    std::vector<SpineDrawOrderKeyframe> BuildDrawOrderTrack(const std::vector<MeshData>& meshDataList,
                                                             const std::vector<std::string>& slotOrder);
    std::vector<SpineAttachmentTrack> BuildAttachmentTimeline(const std::vector<MeshData>& meshDataList);
    // Zero-out sub-threshold deform values and remove temporally redundant
    // deform keyframes (error-bounded linear resampling). File-size control.
    void DecimateDeformTrack(SpineDeformTrack& track, float zeroEps, float errorEps);
};
