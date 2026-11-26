#pragma once

#include "AnimationData.h"
#include "ErrorCode.h"
#include <string>
#include <vector>

struct SpineSlot {
    std::string name;
    std::string bone;
    std::string attachment;
    std::string color;
};

struct MeshWeight {
    int boneIndex = 0;
    float weight = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
};

struct MeshVertex {
    std::vector<MeshWeight> weights;
};

struct SpineAttachment {
    std::string name;
    std::string type = "region";
    float x = 0.0f;
    float y = 0.0f;
    float rotation = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    std::string path;
    std::vector<float> uvs;
    std::vector<unsigned short> triangles;
    std::vector<MeshVertex> vertices;
    int hull = 0;
    // Non-empty => exported as Spine "linkedmesh" (parent + timeline inheritance).
    // Depth-segment attachments (s1..sN) link to the s0 mesh of the same slot so
    // all segments share one deform timeline instead of duplicating it per segment.
    std::string linkedMeshParent;
    // Front-facing-only render triangles for the s0 (parent) mesh attachment.
    // Exported as a custom "renderTriangles" field; standard runtimes ignore it
    // (they render the full "triangles"), while our viewer applies it so back
    // faces never paint over later slots' front faces. Empty = not available.
    std::vector<unsigned short> renderTriangles;
};

struct SpineSkin {
    std::string name;
    std::vector<std::pair<std::string, SpineAttachment>> attachments;
};

class SpineExporter {
public:
    ConversionError Export(const SpineSkeletonData& skeleton, const std::string& outputPath, const ExportConfig& config);

    void SetSlots(const std::vector<SpineSlot>& slots);
    void SetSkins(const std::vector<SpineSkin>& skins);
    void SetFPS(float fps);
    void BuildSetupPose(const Skeleton2DData& skeleton2D, SpineSkeletonData& outSpine);

private:
    std::string BuildSkeletonJSON(const SpineSkeletonData& skeleton, const ExportConfig& config);
    std::string BuildBonesJSON(const SpineSkeletonData& skeleton, const ExportConfig& config);
    std::string BuildSlotsJSON(const ExportConfig& config);
    std::string BuildSkinsJSON(const SpineSkeletonData& skeleton, const ExportConfig& config);
    std::string BuildAnimationsJSON(const SpineSkeletonData& skeleton, const ExportConfig& config);

    std::string Indent(int level);
    std::string FormatFloat(float value, int precision);
    std::string EscapeJSON(const std::string& str);

    std::vector<SpineSlot> m_slots;
    std::vector<SpineSkin> m_skins;
    float m_fps = 30.0f;
};
