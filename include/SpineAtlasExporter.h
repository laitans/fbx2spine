#pragma once

#include "AnimationData.h"
#include "Projector.h"
#include "ErrorCode.h"
#include "SpineExporter.h"
#include <string>
#include <vector>
#include <fstream>

namespace fbxsdk {
    class FbxNode;
    class FbxScene;
}

struct AtlasRegion {
    std::string name;
    int x = 0, y = 0;
    int width = 0, height = 0;
    float rotation = 0.0f;
    float pivotX = 0.5f, pivotY = 0.5f;
};

struct AtlasData {
    std::string imagePath;
    int width = 0;
    int height = 0;
    std::vector<AtlasRegion> regions;
};

struct MeshBoneWeight {
    std::string boneName;
    float weight = 0.0f;
    float worldX = 0.0f;
    float worldY = 0.0f;
    float worldZ = 0.0f;
    float bindWorldX = 0.0f;  // Original bind pose world position (before skinning overwrite)
    float bindWorldY = 0.0f;
    float bindWorldZ = 0.0f;
};

struct MeshVertexData {
    float x = 0.0f, y = 0.0f;
    float u = 0.0f, v = 0.0f;
    std::vector<MeshBoneWeight> boneWeights;
    int cpIdx = -1;  // Control point index for LBS computation
};

struct AnimatedFramePositions {
    float time = 0.0f;
    std::vector<float> positions;  // [x0, y0, z0, x1, y1, z1, ...] per control point
};

struct MeshData {
    std::string name;
    std::string textureName;
    std::vector<MeshVertexData> vertices;
    std::vector<unsigned short> triangles;
    // Per-triangle flag (parallel to triangles / 3): 1 if the triangle's
    // winding was flipped at export because it was back-facing in the bind
    // pose. Needed to recover the TRUE facing at any animation frame: the
    // mesh winding is unified (all front at t0), so facing must XOR this flag.
    std::vector<unsigned char> triFlipped;
    float textureWidth = 0.0f;
    float textureHeight = 0.0f;
    std::vector<AnimatedFramePositions> animatedPositions;  // Per-frame skinned positions from FBX LBS
    std::string partName;       // Body part name (head, torso, arm_L, arm_R, leg_L, leg_R)
    std::string dominantBone;   // Dominant bone of this mesh part (for slot binding)
    float avgDepth = 0.0f;      // Animation-averaged depth (for slot draw order)
    // Depth-segment info: when a mesh is split into multiple segments (each with
    // different triangle order), segmentIndex identifies which segment this is
    // (0-based), segmentCount is the total number of segments for this body part,
    // and baseName is the original mesh name without the "_sN" suffix.
    // segmentStartFrame/segmentEndFrame are the frame range (exclusive end)
    // within animatedPositions that this segment is optimized for; used to
    // build the attachment timeline that switches segments at runtime.
    int segmentIndex = 0;
    int segmentCount = 1;
    int segmentStartFrame = 0;
    int segmentEndFrame = 0;  // exclusive (one past last frame of this segment)
    std::string baseName;       // original name without segment suffix
    // Front-facing-only triangle list (same order as "triangles" but with
    // back-facing triangles of this span's medoid frame removed). Empty when
    // the mesh has no depth segmentation. Used as the RENDER triangle list:
    // cross-slot draw order makes any slot's back layer paint over later
    // slots' front layers (e.g. shirt-sleeve back faces covering the torso at
    // t=10.53 in Samba Dancing), so the renderer draws front faces only.
    // "triangles" keeps the full list: standard runtimes inherit it from the
    // s0 parent mesh and keep today's behavior (no holes from fixed culling).
    std::vector<unsigned short> renderTriangles;
    // For depth-segment attachments built by representative-order clustering:
    // the animation times whose frames are assigned to THIS segment's triangle
    // order. The attachment timeline emits one keyframe per assigned time.
    // Empty for non-segment meshes and for span-based (contiguous) segments.
    std::vector<float> assignedTimes;
};

class SpineAtlasExporter {
public:
    ConversionError ExportAtlas(const AtlasData& atlas, const std::string& atlasPath, const std::string& imagePath);
    ConversionError CreateAtlasFromMesh(const std::string& fbxPath, const std::string& outputDir,
                                       const std::string& baseName, int spriteWidth, int spriteHeight,
                                       const ProjectionConfig& projectionConfig);
    const AtlasData& GetAtlasData() const { return m_atlas; }
    const std::vector<MeshData>& GetMeshDataList() const { return m_meshDataList; }
    const std::unordered_map<std::string, std::string>& GetBoneParentMap() const { return m_boneParentMap; }
    void SetBackfaceCullThreshold(float threshold) { m_backfaceCullThreshold = threshold; }
    // Maximum texture dimension (pixels) packed into the atlas. Source textures
    // larger than this are downscaled (box average) before packing. Mesh UVs are
    // normalized, so downscaling is lossless w.r.t. mapping. Default 2048:
    // Mixamo's 4096x4096 texture makes a ~24MB PNG, which is unusable for games;
    // 2048 brings it to ~6MB with no visible quality loss at typical display size.
    // Set 0 to disable downscaling.
    void SetMaxTextureSize(int maxSize) { m_maxTextureSize = maxSize; }
    // Maximum number of depth segments per body-part mesh. Each segment becomes
    // an independent mesh attachment in the Spine JSON (with its own copy of
    // vertices/uvs/triangles), so the output file size grows roughly linearly
    // with this value. More segments = better per-frame depth ordering (fewer
    // color-block artifacts) but a bigger JSON. Default 4 is a balance; set
    // higher (e.g. 28) if you see color blocks on rotating parts, or 1 to
    // disable segmentation entirely (smallest file).
    void SetMaxDepthSegments(int maxSegments) { m_maxDepthSegments = maxSegments; }
    // Depth bucketing for triangle-order ranking (spine units). Triangles whose
    // depth difference is below this are treated as tied, stopping frame-to-frame
    // order churn that otherwise creates ~1 unique segment order per frame
    // (tens of MB of JSON). 0 disables bucketing.
    void SetDepthBucketSize(float bucket) { m_depthBucketSize = bucket; }

private:
    AtlasData m_atlas;
    std::string m_outputDir;
    std::vector<MeshData> m_meshDataList;
    std::unordered_map<std::string, std::string> m_boneParentMap;
    float m_backfaceCullThreshold = -0.5f;
    int m_maxTextureSize = 2048;
    int m_maxDepthSegments = 4;
    float m_depthBucketSize = 0.0f;

    void ExtractTexturesRecursive(fbxsdk::FbxNode* node, std::vector<std::string>& paths,
                                  std::vector<std::pair<int, int>>& sizes);
    void ExtractMeshDataRecursive(fbxsdk::FbxNode* node, fbxsdk::FbxScene* scene,
                                  const std::unordered_map<std::string, int>& boneNameToIndex,
                                  const ProjectionAxes& axes, float scaleFactor);
    bool WritePNG(const std::string& filepath, const std::vector<unsigned char>& data, int width, int height);
};
