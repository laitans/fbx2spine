#pragma once

#include <string>
#include <vector>
#include <unordered_map>

namespace fbxsdk {
    class FbxManager;
    class FbxScene;
    class FbxNode;
    class FbxAMatrix;
}

struct SubMesh {
    unsigned int vao = 0;
    unsigned int vbo = 0;
    unsigned int ebo = 0;
    int indexCount = 0;
    unsigned int textureObj = 0;
    bool hasTexture = false;
    float diffuseColor[3] = {0.7f, 0.55f, 0.45f};
    std::vector<float> verticesCPU;
    std::vector<unsigned int> indicesCPU;
    std::vector<int> cpIndices;
    std::vector<float> verticesOriginal;
};

struct PreviewBone {
    std::string name;
    fbxsdk::FbxNode* node = nullptr;
};

struct PreviewVertexWeight {
    int boneIndex[4] = {-1, -1, -1, -1};
    float weight[4] = {0, 0, 0, 0};
};

struct PreviewSkinData {
    std::vector<PreviewBone> bones;
    std::unordered_map<std::string, int> boneNameToIndex;
    std::vector<PreviewVertexWeight> vertexWeights;
    std::vector<float> originalPositions;
    std::vector<float> originalNormals;
};

class PreviewRenderer {
public:
    bool Initialize(int width, int height);
    void Cleanup();
    bool LoadFromFBX(const std::string& fbxPath);
    void Render(float cameraYaw, float cameraPitch, float brightness = 1.5f, float zoom = 1.0f, float panX = 0.0f, float panY = 0.0f);
    unsigned int GetTextureID() const { return m_colorTexture; }
    void Resize(int width, int height);
    bool HasMesh() const { return m_meshLoaded; }
    int GetWidth() const { return m_width; }
    int GetHeight() const { return m_height; }

    bool HasAnimation() const { return m_hasAnimation; }
    float GetAnimDuration() const { return m_animDuration; }
    float GetAnimCurrentTime() const { return m_animCurrentTime; }
    bool IsAnimPlaying() const { return m_animPlaying; }
    void SetAnimPlaying(bool playing) { m_animPlaying = playing; }
    void SetAnimCurrentTime(float t);
    float GetAnimSpeed() const { return m_animSpeed; }
    void SetAnimSpeed(float speed) { m_animSpeed = speed; }
    void UpdateAnimation(float deltaTime);

    bool IsShowBindPose() const { return m_showBindPose; }
    void SetShowBindPose(bool show);

private:
    unsigned int m_fbo = 0;
    unsigned int m_colorTexture = 0;
    unsigned int m_depthRenderbuffer = 0;
    unsigned int m_shaderProgram = 0;
    std::vector<SubMesh> m_subMeshes;
    int m_width = 0;
    int m_height = 0;
    bool m_meshLoaded = false;

    float m_minX = 0, m_maxX = 0, m_minY = 0, m_maxY = 0, m_minZ = 0, m_maxZ = 0;
    float m_origMinX = 0, m_origMaxX = 0, m_origMinY = 0, m_origMaxY = 0, m_origMinZ = 0, m_origMaxZ = 0;
    float m_animMinX = 0, m_animMaxX = 0, m_animMinY = 0, m_animMaxY = 0, m_animMinZ = 0, m_animMaxZ = 0;
    bool m_animBBoxComputed = false;

    int m_rootBoneIndex = -1;
    float m_rootBoneBindX = 0, m_rootBoneBindY = 0, m_rootBoneBindZ = 0;
    float m_rootBoneOffsetX = 0, m_rootBoneOffsetY = 0, m_rootBoneOffsetZ = 0;
    float m_unitScale = 1.0f; // FBX unit scale (e.g. 0.01 for cm->m)

    fbxsdk::FbxManager* m_fbxManager = nullptr;
    fbxsdk::FbxScene* m_fbxScene = nullptr;
    PreviewSkinData m_skinData;
    bool m_hasAnimation = false;
    float m_animStartTime = 0.0f;
    float m_animDuration = 0.0f;
    float m_animCurrentTime = 0.0f;
    bool m_animPlaying = false;
    float m_animSpeed = 1.0f;
    bool m_animNeedsSkinUpdate = false;
    bool m_showBindPose = false;

    bool CreateShaderProgram();
    bool CreateFBO(int width, int height);
    void DestroyFBO();
    void CleanupMesh();
    void ComputeViewMatrix(float yaw, float pitch, float* outView16, float panX = 0.0f, float panY = 0.0f);
    void ComputeOrthoMatrix(float* outProj16, float zoom = 1.0f);
    void ComputeAnimationBBox();
    void ApplySkinning(const std::vector<fbxsdk::FbxAMatrix>& boneWorldMatrices);
};
