#pragma once

#include <string>
#include <vector>
#include <unordered_map>

enum class ProjectionMode {
    FrontView,
    SideView,
    CustomView
};

struct Transform3D {
    float tx = 0.0f, ty = 0.0f, tz = 0.0f;
    float rx = 0.0f, ry = 0.0f, rz = 0.0f;
    float sx = 1.0f, sy = 1.0f, sz = 1.0f;
};

struct Transform2D {
    float x = 0.0f, y = 0.0f;
    float rotation = 0.0f;
    float scaleX = 1.0f, scaleY = 1.0f;
};

// 3x3 rotation matrix stored as row-major 9 floats
struct Matrix3x3 {
    float m[9] = {1,0,0, 0,1,0, 0,0,1}; // row-major: m[row*3+col]
};

struct Bone3DKeyframe {
    float time = 0.0f;
    Transform3D transform;
    float worldTx = 0.0f, worldTy = 0.0f, worldTz = 0.0f;
    float worldRx = 0.0f, worldRy = 0.0f, worldRz = 0.0f;
    Matrix3x3 worldRotMatrix; // 3x3 rotation from global transform
};

struct Bone3DTrack {
    std::string boneName;
    std::vector<Bone3DKeyframe> keyframes;
};

struct Bone3DNode {
    std::string name;
    std::string parentName;
    int depth = 0;
    Transform3D localTransform;
    Transform3D globalTransform;
    Matrix3x3 globalRotMatrix; // 3x3 rotation from global transform
    std::vector<Bone3DTrack> tracks;
};

struct AnimationStackInfo {
    std::string name;
    double duration = 0.0;
    double startTime = 0.0;
    double stopTime = 0.0;
};

struct Skeleton3DData {
    std::string name;
    std::string sourceFile;
    int versionMajor = 0, versionMinor = 0, versionRevision = 0;
    std::vector<Bone3DNode> bones;
    std::unordered_map<std::string, int> boneIndexMap;
    double duration = 0.0;
    double startTime = 0.0;
    std::vector<AnimationStackInfo> animationStacks;
};

struct Bone2DKeyframe {
    float time = 0.0f;
    Transform2D transform;
};

struct Bone2DTrack {
    std::string boneName;
    std::string parentName;
    std::vector<Bone2DKeyframe> keyframes;
};

struct Skeleton2DData {
    std::string name;
    std::vector<Bone2DTrack> tracks;
    double duration = 0.0;
    double startTime = 0.0;
};

struct SpineTranslateKeyframe {
    float time = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
};

struct SpineRotateKeyframe {
    float time = 0.0f;
    float value = 0.0f;
};

struct SpineScaleKeyframe {
    float time = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
};

struct SpineDeformKeyframe {
    float time = 0.0f;
    std::vector<float> vertices; // per-(vertex,bone) bone-local offsets [dx0_b0, dy0_b0, dx0_b1, dy0_b1, ...]
};

struct SpineDeformTrack {
    std::string skinName;       // "default"
    std::string slotName;       // e.g. "Body_mesh_slot"
    std::string attachmentName; // e.g. "Body_mesh"
    std::vector<SpineDeformKeyframe> keyframes;
};

// Draw order animation: per-frame slot reordering relative to setup pose.
// Each offset moves a slot by `offset` positions from its setup-pose index.
struct SpineDrawOrderOffset {
    std::string slotName;
    int offset = 0;
};

struct SpineDrawOrderKeyframe {
    float time = 0.0f;
    std::vector<SpineDrawOrderOffset> offsets; // only non-zero offsets
};

// Attachment timeline: switches which attachment is visible on a slot at given times.
// Used for depth-segment mesh switching to fix color block artifacts.
struct SpineAttachmentKeyframe {
    float time = 0.0f;
    std::string attachmentName;
};

struct SpineAttachmentTrack {
    std::string skinName;
    std::string slotName;
    std::string setupAttachmentName;  // key in JSON (setup pose attachment name)
    std::vector<SpineAttachmentKeyframe> keyframes;
};

struct SpineBoneAnimation {
    std::string name;
    std::string parent;
    std::vector<SpineTranslateKeyframe> translate;
    std::vector<SpineRotateKeyframe> rotate;
    std::vector<SpineScaleKeyframe> scale;
};

struct SpineAnimation {
    std::string name;
    std::string duration;
    std::vector<SpineBoneAnimation> bones;
    std::vector<SpineDeformTrack> deform;
    std::vector<SpineDrawOrderKeyframe> drawOrder;
    std::vector<SpineAttachmentTrack> attachments;  // attachment timeline (segment switching)
};

struct SpineBoneSetup {
    std::string name;
    std::string parent;
    float x = 0.0f;
    float y = 0.0f;
    float rotation = 0.0f;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
};

struct SpineSkeletonData {
    std::string name;
    std::string spineVersion;
    std::string exportDate;
    float width = 0.0f;
    float height = 0.0f;
    std::vector<SpineBoneSetup> bones;
    std::vector<SpineAnimation> animations;
};

struct ProjectionConfig {
    ProjectionMode mode = ProjectionMode::FrontView;
    bool flipX = false;
    bool flipY = false;
    float scaleFactor = 1.0f;

    float viewDirX = 1.0f;
    float viewDirY = 0.0f;
    float viewDirZ = 0.0f;
    float upDirX = 0.0f;
    float upDirY = 1.0f;
    float upDirZ = 0.0f;

    // Perspective projection: scales points around the model center by
    // camDist/(camDist+depth-centerDepth), so the model center keeps
    // orthographic size while nearer parts are magnified and farther parts
    // shrink (like a 3D viewer aiming at the model).
    bool perspective = false;
    float cameraDistance = 0.0f; // <=0 means auto: 3x model depth radius
    float projCenterX = 0.0f;    // model center on screen plane (auto-computed)
    float projCenterY = 0.0f;
    float projCenterDepth = 0.0f;
};

struct BoneMapping {
    std::string source;
    std::string target;
    bool isIgnored = false;
};

struct RetargetConfig {
    std::string mappingFile;
    std::vector<BoneMapping> mappings;
    std::vector<std::string> ignoredBones;
};

struct SimplifyConfig {
    float positionEpsilon = 0.01f;
    float rotationEpsilon = 0.1f;
    float scaleEpsilon = 0.001f;
};

struct ExportConfig {
    std::string outputPath;
    int positionPrecision = 2;
    int rotationPrecision = 2;
    int scalePrecision = 3;
    int timePrecision = 4;
};

struct AtlasExportConfig {
    int maxWidth = 512;
    int maxHeight = 512;
    float brightness = 1.0f;
    float backfaceCullThreshold = -0.5f;
};
