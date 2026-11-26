#pragma once

#include "AnimationData.h"
#include "ErrorCode.h"
#include <set>
#include <functional>

struct ParentRemapEntry {
    std::string boneOriginalName;
    std::string newParentOriginalName;
};

class Retargeter {
public:
    ConversionError LoadMapping(const std::string& filepath);
    Skeleton2DData Retarget(const Skeleton2DData& source, const RetargetConfig& config);

    const std::vector<BoneMapping>& GetMappings() const { return m_mappings; }

private:
    void RecalculateLocalTransforms(Skeleton2DData& skeleton, const Skeleton2DData& original,
                                     const std::unordered_map<std::string, ParentRemapEntry>& parentRemap,
                                     const std::set<std::string>& ignoredSet);
    std::string RemapBoneName(const std::string& sourceName, const RetargetConfig& config);
    bool IsIgnored(const std::string& boneName, const std::vector<std::string>& ignored);
    std::string FindParentInNewSkeleton(const std::string& originalParent, const RetargetConfig& config);

    std::vector<BoneMapping> m_mappings;
};
