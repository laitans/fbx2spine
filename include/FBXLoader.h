#pragma once

#include "AnimationData.h"
#include "ErrorCode.h"
#include <string>
#include <memory>
#include <map>
#include <set>

namespace fbxsdk {
    class FbxNode;
    class FbxAMatrix;
}

class FBXLoader {
public:
    FBXLoader();
    ~FBXLoader();

    ConversionError LoadFile(const std::string& filepath);
    const Skeleton3DData& GetSkeletonData() const { return m_skeletonData; }

    void ConvertAxisSystem();
    void ConvertUnits();

    ConversionError ExtractSkeleton();
    ConversionError ExtractAnimation(double sampleRate);

    std::vector<AnimationStackInfo> GetAnimationStacks() const;
    void SetActiveAnimationStack(const std::string& name);
    void SetActiveAnimationStack(int index);

private:
    struct FbxImpl;
    std::unique_ptr<FbxImpl> pImpl;

    Skeleton3DData m_skeletonData;
    int m_selectedAnimStackIndex = -1;
    std::set<std::string> m_skinBoneNames;

    void CollectSkinBones();
    void CollectSkinBonesRecursive(fbxsdk::FbxNode* node);
    bool SubtreeHasBone(fbxsdk::FbxNode* node) const;
    void ExtractSkeletonRecursive(fbxsdk::FbxNode* node, const std::string& parentName, int depth, std::map<std::string, int>& parentDepthMap);
    fbxsdk::FbxNode* FindNodeByName(fbxsdk::FbxNode* node, const std::string& name);
    Transform3D FbxAMatrixToTransform3D(const fbxsdk::FbxAMatrix& matrix);
};
