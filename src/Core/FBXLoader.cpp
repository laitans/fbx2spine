#include "FBXLoader.h"
#include "Logger.h"
#include "ErrorCode.h"
#include "MathUtils.h"
#include "UnicodePath.h"

#include <fbxsdk.h>
#include <cmath>
#include <map>

struct FBXLoader::FbxImpl {
    FbxManager* manager = nullptr;
    FbxScene* scene = nullptr;
    FbxImporter* importer = nullptr;

    ~FbxImpl() {
        if (importer) importer->Destroy();
        if (scene) scene->Destroy();
        if (manager) manager->Destroy();
    }
};

FBXLoader::FBXLoader() : pImpl(std::make_unique<FbxImpl>()) {}

FBXLoader::~FBXLoader() = default;

ConversionError FBXLoader::LoadFile(const std::string& filepath) {
    if (pImpl->manager) {
        if (pImpl->scene) pImpl->scene->Destroy();
        if (pImpl->importer) pImpl->importer->Destroy();
        pImpl->manager->Destroy();
        pImpl->manager = nullptr;
    }

    pImpl->manager = FbxManager::Create();
    if (!pImpl->manager) {
        return ConversionError(ErrorCode::FBX_SDK_INIT_FAILED, ErrorCodeToString(ErrorCode::FBX_SDK_INIT_FAILED), "Failed to create FbxManager");
    }

    FbxIOSettings* ios = FbxIOSettings::Create(pImpl->manager, IOSROOT);
    pImpl->manager->SetIOSettings(ios);

    pImpl->importer = FbxImporter::Create(pImpl->manager, "");
    std::string safePath = UnicodePath::GetFBXSafePath(filepath);
    if (!pImpl->importer->Initialize(safePath.c_str(), -1, pImpl->manager->GetIOSettings())) {
        std::string error = pImpl->importer->GetStatus().GetErrorString();
        return ConversionError(ErrorCode::FBX_LOAD_FAILED, ErrorCodeToString(ErrorCode::FBX_LOAD_FAILED), error);
    }

    pImpl->scene = FbxScene::Create(pImpl->manager, "");
    if (!pImpl->scene) {
        return ConversionError(ErrorCode::FBX_LOAD_FAILED, ErrorCodeToString(ErrorCode::FBX_LOAD_FAILED), "Failed to create FbxScene");
    }

    if (!pImpl->importer->Import(pImpl->scene)) {
        UnicodePath::CleanupTempFBX(safePath);
        std::string error = pImpl->importer->GetStatus().GetErrorString();
        return ConversionError(ErrorCode::FBX_LOAD_FAILED, ErrorCodeToString(ErrorCode::FBX_LOAD_FAILED), error);
    }

    UnicodePath::CleanupTempFBX(safePath);

    int major, minor, revision;
    pImpl->importer->GetFileVersion(major, minor, revision);
    m_skeletonData.versionMajor = major;
    m_skeletonData.versionMinor = minor;
    m_skeletonData.versionRevision = revision;
    m_skeletonData.sourceFile = filepath;

    m_skeletonData.animationStacks.clear();
    m_selectedAnimStackIndex = -1;
    for (int i = 0; i < pImpl->scene->GetSrcObjectCount<FbxAnimStack>(); ++i) {
        FbxAnimStack* stack = pImpl->scene->GetSrcObject<FbxAnimStack>(i);
        if (!stack) continue;

        AnimationStackInfo info;
        info.name = stack->GetName();

        FbxTakeInfo* takeInfo = pImpl->scene->GetTakeInfo(stack->GetName());
        if (takeInfo) {
            info.startTime = takeInfo->mLocalTimeSpan.GetStart().GetSecondDouble();
            info.stopTime = takeInfo->mLocalTimeSpan.GetStop().GetSecondDouble();
            info.duration = info.stopTime - info.startTime;
        }

        m_skeletonData.animationStacks.push_back(info);
    }

    if (!m_skeletonData.animationStacks.empty()) {
        m_selectedAnimStackIndex = 0;
    }

    Logger::Instance().Info("FBX file loaded: " + filepath);
    Logger::Instance().Info("FBX version: " + std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(revision));

    return ConversionError();
}

void FBXLoader::ConvertAxisSystem() {
    FbxAxisSystem targetAxis(FbxAxisSystem::eYAxis, FbxAxisSystem::eParityEven, FbxAxisSystem::eRightHanded);
    targetAxis.ConvertScene(pImpl->scene);

    Logger::Instance().Info("Axis system converted to Y-Up, Z-Forward, Right-Handed");
}

void FBXLoader::ConvertUnits() {
    FbxSystemUnit srcUnit = pImpl->scene->GetGlobalSettings().GetSystemUnit();
    if (srcUnit != FbxSystemUnit::cm) {
        FbxSystemUnit::cm.ConvertScene(pImpl->scene);
        Logger::Instance().Info("Unit converted to cm");
    }
}

ConversionError FBXLoader::ExtractSkeleton() {
    FbxNode* rootNode = pImpl->scene->GetRootNode();
    if (!rootNode) {
        return ConversionError(ErrorCode::FBX_LOAD_FAILED, ErrorCodeToString(ErrorCode::FBX_LOAD_FAILED), "No root node found");
    }

    m_skeletonData.bones.clear();
    m_skeletonData.boneIndexMap.clear();

    CollectSkinBones();

    std::map<std::string, int> parentDepthMap;

    for (int i = 0; i < rootNode->GetChildCount(); ++i) {
        FbxNode* childNode = rootNode->GetChild(i);
        ExtractSkeletonRecursive(childNode, "", 0, parentDepthMap);
    }

    Logger::Instance().Info("Extracted " + std::to_string(m_skeletonData.bones.size()) + " bones");

    return ConversionError();
}

void FBXLoader::ExtractSkeletonRecursive(fbxsdk::FbxNode* node, const std::string& parentName, int depth, std::map<std::string, int>& parentDepthMap) {
    if (!node) return;

    FbxNodeAttribute* attr = node->GetNodeAttribute();
    bool isExplicitSkeleton = (attr && attr->GetAttributeType() == FbxNodeAttribute::eSkeleton);
    bool isSkinLinked = (m_skinBoneNames.count(node->GetName()) > 0);
    bool isMeshNode = (attr && attr->GetAttributeType() == FbxNodeAttribute::eMesh);

    bool isStructuralBone = false;
    if (!isExplicitSkeleton && !isSkinLinked && !isMeshNode) {
        isStructuralBone = SubtreeHasBone(node);
    }

    bool isBone = isExplicitSkeleton || isSkinLinked || isStructuralBone;

    if (isBone) {
        Bone3DNode bone;
        bone.name = node->GetName();
        bone.parentName = parentName;
        bone.depth = depth;

        FbxTime t;
        t.SetSecondDouble(0.0);

        FbxAMatrix globalTransform = node->EvaluateGlobalTransform(t);
        FbxAMatrix parentGlobal;
        FbxNode* parentNode = node->GetParent();
        if (parentNode) {
            parentGlobal = parentNode->EvaluateGlobalTransform(t);
        }

        FbxAMatrix localTransform = parentGlobal.Inverse() * globalTransform;

        FbxVector4 globalT = globalTransform.GetT();
        FbxVector4 globalR = globalTransform.GetR();
        FbxVector4 localT = localTransform.GetT();
        FbxVector4 localR = localTransform.GetR();
        FbxVector4 localS = localTransform.GetS();

        const char* boneType = "skeleton";
        if (isSkinLinked && !isExplicitSkeleton) boneType = "skin-linked";
        else if (isStructuralBone) boneType = "structural";
        else if (isSkinLinked) boneType = "skeleton+skin";

        Logger::Instance().Info("  Bone '" + std::string(node->GetName()) +
            "' (" + boneType + ")" +
            " GlobalT: (" + std::to_string(globalT[0]) + ", " + std::to_string(globalT[1]) + ", " + std::to_string(globalT[2]) + ")" +
            " LocalT: (" + std::to_string(localT[0]) + ", " + std::to_string(localT[1]) + ", " + std::to_string(localT[2]) + ")" +
            " LocalR: (" + std::to_string(localR[0]) + ", " + std::to_string(localR[1]) + ", " + std::to_string(localR[2]) + ")");

        bone.localTransform.tx = static_cast<float>(localT[0]);
        bone.localTransform.ty = static_cast<float>(localT[1]);
        bone.localTransform.tz = static_cast<float>(localT[2]);
        bone.localTransform.rx = static_cast<float>(localR[0]);
        bone.localTransform.ry = static_cast<float>(localR[1]);
        bone.localTransform.rz = static_cast<float>(localR[2]);
        bone.localTransform.sx = static_cast<float>(localS[0]);
        bone.localTransform.sy = static_cast<float>(localS[1]);
        bone.localTransform.sz = static_cast<float>(localS[2]);

        bone.globalTransform.tx = static_cast<float>(globalT[0]);
        bone.globalTransform.ty = static_cast<float>(globalT[1]);
        bone.globalTransform.tz = static_cast<float>(globalT[2]);
        bone.globalTransform.rx = static_cast<float>(globalR[0]);
        bone.globalTransform.ry = static_cast<float>(globalR[1]);
        bone.globalTransform.rz = static_cast<float>(globalR[2]);

        // Extract 3x3 rotation matrix from global transform (normalize rows to remove scale)
        for (int row = 0; row < 3; ++row) {
            float r0 = static_cast<float>(globalTransform.GetRow(row)[0]);
            float r1 = static_cast<float>(globalTransform.GetRow(row)[1]);
            float r2 = static_cast<float>(globalTransform.GetRow(row)[2]);
            float len = sqrtf(r0*r0 + r1*r1 + r2*r2);
            if (len > 1e-6f) { r0 /= len; r1 /= len; r2 /= len; }
            bone.globalRotMatrix.m[row * 3 + 0] = r0;
            bone.globalRotMatrix.m[row * 3 + 1] = r1;
            bone.globalRotMatrix.m[row * 3 + 2] = r2;
        }

        int idx = static_cast<int>(m_skeletonData.bones.size());
        m_skeletonData.boneIndexMap[bone.name] = idx;
        parentDepthMap[bone.name] = depth;
        m_skeletonData.bones.push_back(bone);
    }

    for (int i = 0; i < node->GetChildCount(); ++i) {
        FbxNode* childNode = node->GetChild(i);
        std::string currentParent = isBone ? node->GetName() : parentName;
        int currentDepth = isBone ? depth + 1 : depth;
        ExtractSkeletonRecursive(childNode, currentParent, currentDepth, parentDepthMap);
    }
}

ConversionError FBXLoader::ExtractAnimation(double sampleRate) {
    if (sampleRate <= 0) {
        return ConversionError(ErrorCode::INVALID_CONFIG, ErrorCodeToString(ErrorCode::INVALID_CONFIG), "sampleRate must be > 0");
    }

    if (m_selectedAnimStackIndex < 0 || m_selectedAnimStackIndex >= static_cast<int>(m_skeletonData.animationStacks.size())) {
        return ConversionError(ErrorCode::FBX_NO_ANIMATION, ErrorCodeToString(ErrorCode::FBX_NO_ANIMATION), "No animation stack selected");
    }

    int stackCount = pImpl->scene->GetSrcObjectCount<FbxAnimStack>();
    if (m_selectedAnimStackIndex >= stackCount) {
        return ConversionError(ErrorCode::FBX_NO_ANIMATION, ErrorCodeToString(ErrorCode::FBX_NO_ANIMATION), "Selected animation stack index out of range");
    }

    FbxAnimStack* animStack = pImpl->scene->GetSrcObject<FbxAnimStack>(m_selectedAnimStackIndex);

    if (!animStack) {
        return ConversionError(ErrorCode::FBX_NO_ANIMATION, ErrorCodeToString(ErrorCode::FBX_NO_ANIMATION));
    }

    FbxTakeInfo* takeInfo = pImpl->scene->GetTakeInfo(animStack->GetName());
    if (!takeInfo) {
        return ConversionError(ErrorCode::FBX_NO_ANIMATION, ErrorCodeToString(ErrorCode::FBX_NO_ANIMATION), "No take info");
    }

    FbxTime startTime = takeInfo->mLocalTimeSpan.GetStart();
    FbxTime endTime = takeInfo->mLocalTimeSpan.GetStop();
    m_skeletonData.duration = endTime.GetSecondDouble() - startTime.GetSecondDouble();
    m_skeletonData.startTime = startTime.GetSecondDouble();

    if (m_skeletonData.duration <= 0 || m_skeletonData.bones.empty()) {
        return ConversionError(ErrorCode::FBX_NO_ANIMATION, ErrorCodeToString(ErrorCode::FBX_NO_ANIMATION), "No animation data");
    }

    for (auto& bone : m_skeletonData.bones) {
        bone.tracks.clear();
    }

    FbxTime frameInterval;
    frameInterval.SetSecondDouble(1.0 / sampleRate);

    int frameCount = static_cast<int>(m_skeletonData.duration * sampleRate) + 1;

    for (auto& bone : m_skeletonData.bones) {
        Bone3DTrack track;
        track.boneName = bone.name;

        FbxNode* node = nullptr;
        for (int i = 0; i < pImpl->scene->GetRootNode()->GetChildCount(); ++i) {
            node = FindNodeByName(pImpl->scene->GetRootNode()->GetChild(i), bone.name);
            if (node) break;
        }

        if (!node) continue;

        FbxAnimLayer* animLayer = animStack->GetMember<FbxAnimLayer>();
        if (!animLayer) continue;

        for (int frameIdx = 0; frameIdx < frameCount; ++frameIdx) {
            FbxTime t;
            t.SetSecondDouble(startTime.GetSecondDouble() + static_cast<double>(frameIdx) / sampleRate);

            FbxAMatrix globalTransform = node->EvaluateGlobalTransform(t);
            FbxAMatrix parentGlobal;
            FbxNode* parentNode = node->GetParent();
            if (parentNode) {
                parentGlobal = parentNode->EvaluateGlobalTransform(t);
            }
            FbxAMatrix localTransform = parentGlobal.Inverse() * globalTransform;

            FbxVector4 localT = localTransform.GetT();
            FbxVector4 localR = localTransform.GetR();
            FbxVector4 localS = localTransform.GetS();
            FbxVector4 globalT = globalTransform.GetT();
            FbxVector4 globalR = globalTransform.GetR();

            Bone3DKeyframe kf;
            kf.time = static_cast<float>(t.GetSecondDouble() - m_skeletonData.startTime);
            kf.transform.tx = static_cast<float>(localT[0]);
            kf.transform.ty = static_cast<float>(localT[1]);
            kf.transform.tz = static_cast<float>(localT[2]);
            kf.transform.rx = static_cast<float>(localR[0]);
            kf.transform.ry = static_cast<float>(localR[1]);
            kf.transform.rz = static_cast<float>(localR[2]);
            kf.transform.sx = static_cast<float>(localS[0]);
            kf.transform.sy = static_cast<float>(localS[1]);
            kf.transform.sz = static_cast<float>(localS[2]);
            kf.worldTx = static_cast<float>(globalT[0]);
            kf.worldTy = static_cast<float>(globalT[1]);
            kf.worldTz = static_cast<float>(globalT[2]);
            kf.worldRx = static_cast<float>(globalR[0]);
            kf.worldRy = static_cast<float>(globalR[1]);
            kf.worldRz = static_cast<float>(globalR[2]);

            // Extract 3x3 rotation matrix from global transform (normalize rows to remove scale)
            for (int row = 0; row < 3; ++row) {
                float r0 = static_cast<float>(globalTransform.GetRow(row)[0]);
                float r1 = static_cast<float>(globalTransform.GetRow(row)[1]);
                float r2 = static_cast<float>(globalTransform.GetRow(row)[2]);
                float len = sqrtf(r0*r0 + r1*r1 + r2*r2);
                if (len > 1e-6f) { r0 /= len; r1 /= len; r2 /= len; }
                kf.worldRotMatrix.m[row * 3 + 0] = r0;
                kf.worldRotMatrix.m[row * 3 + 1] = r1;
                kf.worldRotMatrix.m[row * 3 + 2] = r2;
            }

            track.keyframes.push_back(kf);
        }

        if (!track.keyframes.empty()) {
            bone.tracks.push_back(track);
        }
    }

    Logger::Instance().Info("Extracted animation: " + std::to_string(frameCount) + " frames, duration: " + std::to_string(m_skeletonData.duration) + "s");

    return ConversionError();
}

std::vector<AnimationStackInfo> FBXLoader::GetAnimationStacks() const {
    return m_skeletonData.animationStacks;
}

void FBXLoader::SetActiveAnimationStack(const std::string& name) {
    for (int i = 0; i < static_cast<int>(m_skeletonData.animationStacks.size()); ++i) {
        if (m_skeletonData.animationStacks[i].name == name) {
            m_selectedAnimStackIndex = i;
            Logger::Instance().Info("Active animation stack set to: " + name + " (index " + std::to_string(i) + ")");
            return;
        }
    }
    Logger::Instance().Warn("Animation stack not found: " + name + ", using first available");
    if (!m_skeletonData.animationStacks.empty()) {
        m_selectedAnimStackIndex = 0;
    }
}

void FBXLoader::SetActiveAnimationStack(int index) {
    if (index >= 0 && index < static_cast<int>(m_skeletonData.animationStacks.size())) {
        m_selectedAnimStackIndex = index;
        Logger::Instance().Info("Active animation stack set to: " + m_skeletonData.animationStacks[index].name + " (index " + std::to_string(index) + ")");
    } else {
        Logger::Instance().Warn("Animation stack index " + std::to_string(index) + " out of range (0-" + std::to_string(m_skeletonData.animationStacks.size() - 1) + "), using first available");
        if (!m_skeletonData.animationStacks.empty()) {
            m_selectedAnimStackIndex = 0;
        }
    }
}

void FBXLoader::CollectSkinBones() {
    m_skinBoneNames.clear();
    FbxNode* rootNode = pImpl->scene->GetRootNode();
    if (!rootNode) return;

    CollectSkinBonesRecursive(rootNode);

    Logger::Instance().Info("Skin cluster scan: found " + std::to_string(m_skinBoneNames.size()) + " skin-linked bones");
    for (const auto& name : m_skinBoneNames) {
        Logger::Instance().Info("  Skin bone: " + name);
    }
}

void FBXLoader::CollectSkinBonesRecursive(fbxsdk::FbxNode* node) {
    if (!node) return;

    FbxNodeAttribute* attr = node->GetNodeAttribute();
    if (attr && attr->GetAttributeType() == FbxNodeAttribute::eMesh) {
        FbxMesh* mesh = node->GetMesh();
        if (mesh) {
            int skinCount = mesh->GetDeformerCount(FbxDeformer::eSkin);
            for (int i = 0; i < skinCount; ++i) {
                FbxSkin* skin = static_cast<FbxSkin*>(mesh->GetDeformer(i, FbxDeformer::eSkin));
                if (!skin) continue;

                int clusterCount = skin->GetClusterCount();
                for (int j = 0; j < clusterCount; ++j) {
                    FbxCluster* cluster = skin->GetCluster(j);
                    if (cluster && cluster->GetLink()) {
                        m_skinBoneNames.insert(cluster->GetLink()->GetName());
                    }
                }
            }
        }
    }

    for (int i = 0; i < node->GetChildCount(); ++i) {
        CollectSkinBonesRecursive(node->GetChild(i));
    }
}

bool FBXLoader::SubtreeHasBone(fbxsdk::FbxNode* node) const {
    if (!node) return false;

    FbxNodeAttribute* attr = node->GetNodeAttribute();
    if (attr && attr->GetAttributeType() == FbxNodeAttribute::eSkeleton) return true;
    if (m_skinBoneNames.count(node->GetName()) > 0) return true;

    for (int i = 0; i < node->GetChildCount(); ++i) {
        if (SubtreeHasBone(node->GetChild(i))) return true;
    }

    return false;
}

fbxsdk::FbxNode* FBXLoader::FindNodeByName(fbxsdk::FbxNode* node, const std::string& name) {
    if (!node) return nullptr;
    if (std::string(node->GetName()) == name) return node;
    for (int i = 0; i < node->GetChildCount(); ++i) {
        FbxNode* found = FindNodeByName(node->GetChild(i), name);
        if (found) return found;
    }
    return nullptr;
}

Transform3D FBXLoader::FbxAMatrixToTransform3D(const fbxsdk::FbxAMatrix& matrix) {
    Transform3D t;
    t.tx = static_cast<float>(matrix.GetT().mData[0]);
    t.ty = static_cast<float>(matrix.GetT().mData[1]);
    t.tz = static_cast<float>(matrix.GetT().mData[2]);
    t.rx = static_cast<float>(matrix.GetR().mData[0]);
    t.ry = static_cast<float>(matrix.GetR().mData[1]);
    t.rz = static_cast<float>(matrix.GetR().mData[2]);
    t.sx = static_cast<float>(matrix.GetS().mData[0]);
    t.sy = static_cast<float>(matrix.GetS().mData[1]);
    t.sz = static_cast<float>(matrix.GetS().mData[2]);
    return t;
}
