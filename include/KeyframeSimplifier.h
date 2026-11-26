#pragma once

#include "AnimationData.h"

class KeyframeSimplifier {
public:
    Skeleton2DData Simplify(const Skeleton2DData& skeleton, const SimplifyConfig& config);

private:
    bool IsConstantTrack(const std::vector<Bone2DKeyframe>& keyframes);
    std::vector<Bone2DKeyframe> SimplifyPositionTrack(const std::vector<Bone2DKeyframe>& keyframes, float epsilon);
    std::vector<Bone2DKeyframe> SimplifyRotationTrack(const std::vector<Bone2DKeyframe>& keyframes, float epsilon);
    std::vector<Bone2DKeyframe> SimplifyScaleTrack(const std::vector<Bone2DKeyframe>& keyframes, float epsilon);
    std::vector<Bone2DKeyframe> DouglasPeucker(const std::vector<float>& values,
                                                const std::vector<float>& times,
                                                float epsilon);
};
