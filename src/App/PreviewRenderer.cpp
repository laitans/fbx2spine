#include "PreviewRenderer.h"
#include "UnicodePath.h"
#include <glad/glad.h>
#include <fbxsdk.h>
#include <cmath>
#include <cstring>
#include <fstream>
#include <vector>
#include <algorithm>
#include <functional>
#include <filesystem>

namespace fs = std::filesystem;

#include <stb_image.h>

#ifdef ERROR
#undef ERROR
#endif

#ifndef GL_REPEAT
#define GL_REPEAT 0x2901
#endif

#ifndef GL_DYNAMIC_DRAW
#define GL_DYNAMIC_DRAW 0x88E8
#endif

#include <Logger.h>

static const int kFloatsPerVertex = 8;

static std::vector<fbxsdk::FbxAMatrix> s_bindWorldMatrices;
static fbxsdk::FbxAMatrix s_meshBindMatrix;

static const char* kVertSrc = R"(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
uniform mat4 uModel;
uniform mat4 uView;
uniform mat4 uProj;
out vec3 vNormal;
out vec3 vWorldPos;
out vec2 vUV;
void main() {
    vec4 worldPos = uModel * vec4(aPos, 1.0);
    vWorldPos = worldPos.xyz;
    vNormal = mat3(transpose(inverse(uModel))) * aNormal;
    vUV = aUV;
    gl_Position = uProj * uView * worldPos;
}
)";

static const char* kFragSrc = R"(
#version 330 core
in vec3 vNormal;
in vec3 vWorldPos;
in vec2 vUV;
uniform vec3 uLightDir;
uniform vec3 uCameraPos;
uniform sampler2D uDiffuseMap;
uniform bool uHasTexture;
uniform vec3 uDiffuseColor;
uniform float uBrightness;
out vec4 FragColor;
void main() {
    vec3 N = normalize(vNormal);
    vec3 L = normalize(uLightDir);
    float diff = abs(dot(N, L));
    float amb = 0.45;
    vec3 baseColor;
    if (uHasTexture) {
        baseColor = texture(uDiffuseMap, vUV).rgb;
    } else {
        baseColor = uDiffuseColor;
    }
    vec3 color = baseColor * (amb + diff * 0.55);
    color *= uBrightness;
    FragColor = vec4(color, 1.0);
}
)";

static unsigned int CompileShader(unsigned int type, const char* src) {
    unsigned int shader = glad_glCreateShader(type);
    glad_glShaderSource(shader, 1, &src, nullptr);
    glad_glCompileShader(shader);
    int ok;
    glad_glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glad_glGetShaderInfoLog(shader, 512, nullptr, log);
        Logger::Instance().Error(std::string("Shader compile error: ") + log);
        glad_glDeleteShader(shader);
        return 0;
    }
    return shader;
}

bool PreviewRenderer::CreateShaderProgram() {
    unsigned int vs = CompileShader(GL_VERTEX_SHADER, kVertSrc);
    unsigned int fs = CompileShader(GL_FRAGMENT_SHADER, kFragSrc);
    if (!vs || !fs) return false;

    m_shaderProgram = glad_glCreateProgram();
    glad_glAttachShader(m_shaderProgram, vs);
    glad_glAttachShader(m_shaderProgram, fs);
    glad_glLinkProgram(m_shaderProgram);

    int ok;
    glad_glGetProgramiv(m_shaderProgram, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        glad_glGetProgramInfoLog(m_shaderProgram, 512, nullptr, log);
        Logger::Instance().Error(std::string("Shader link error: ") + log);
        return false;
    }

    glad_glDeleteShader(vs);
    glad_glDeleteShader(fs);
    return true;
}

bool PreviewRenderer::CreateFBO(int width, int height) {
    glad_glGenFramebuffers(1, &m_fbo);
    glad_glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);

    glad_glGenTextures(1, &m_colorTexture);
    glad_glBindTexture(GL_TEXTURE_2D, m_colorTexture);
    glad_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glad_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_colorTexture, 0);

    glad_glGenRenderbuffers(1, &m_depthRenderbuffer);
    glad_glBindRenderbuffer(GL_RENDERBUFFER, m_depthRenderbuffer);
    glad_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
    glad_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_depthRenderbuffer);

    if (glad_glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        Logger::Instance().Error("FBO incomplete");
        return false;
    }

    glad_glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return true;
}

void PreviewRenderer::DestroyFBO() {
    if (m_fbo) { glad_glDeleteFramebuffers(1, &m_fbo); m_fbo = 0; }
    if (m_colorTexture) { glad_glDeleteTextures(1, &m_colorTexture); m_colorTexture = 0; }
    if (m_depthRenderbuffer) { glad_glDeleteRenderbuffers(1, &m_depthRenderbuffer); m_depthRenderbuffer = 0; }
}

bool PreviewRenderer::Initialize(int width, int height) {
    if (!gladLoadGL()) {
        Logger::Instance().Error("Failed to load OpenGL functions");
        return false;
    }

    if (!CreateShaderProgram()) return false;
    if (!CreateFBO(width, height)) return false;

    m_width = width;
    m_height = height;
    return true;
}

void PreviewRenderer::Cleanup() {
    DestroyFBO();
    if (m_shaderProgram) { glad_glDeleteProgram(m_shaderProgram); m_shaderProgram = 0; }
    CleanupMesh();
}

void PreviewRenderer::CleanupMesh() {
    for (auto& sm : m_subMeshes) {
        if (sm.vao) { glad_glDeleteVertexArrays(1, &sm.vao); sm.vao = 0; }
        if (sm.vbo) { glad_glDeleteBuffers(1, &sm.vbo); sm.vbo = 0; }
        if (sm.ebo) { glad_glDeleteBuffers(1, &sm.ebo); sm.ebo = 0; }
        if (sm.textureObj) { glad_glDeleteTextures(1, &sm.textureObj); sm.textureObj = 0; }
    }
    m_subMeshes.clear();
    m_meshLoaded = false;

    m_skinData.bones.clear();
    m_skinData.boneNameToIndex.clear();
    m_skinData.vertexWeights.clear();
    m_skinData.originalPositions.clear();
    m_skinData.originalNormals.clear();
    s_bindWorldMatrices.clear();
    s_meshBindMatrix.SetIdentity();
    m_hasAnimation = false;
    m_animDuration = 0.0f;
    m_animCurrentTime = 0.0f;
    m_animPlaying = false;

    if (m_fbxScene) { m_fbxScene->Destroy(); m_fbxScene = nullptr; }
    if (m_fbxManager) { m_fbxManager->Destroy(); m_fbxManager = nullptr; }
}

void PreviewRenderer::Resize(int width, int height) {
    if (width <= 0 || height <= 0) return;
    if (m_width > 0 && m_height > 0
        && abs(width - m_width) <= 4 && abs(height - m_height) <= 4) return;
    DestroyFBO();
    CreateFBO(width, height);
    m_width = width;
    m_height = height;
}

void PreviewRenderer::ComputeViewMatrix(float yaw, float pitch, float* outView16, float panX, float panY) {
    float yawRad = yaw * 3.14159265f / 180.0f;
    float pitchRad = pitch * 3.14159265f / 180.0f;

    float vx = cosf(pitchRad) * cosf(yawRad);
    float vy = sinf(pitchRad);
    float vz = cosf(pitchRad) * sinf(yawRad);

    float rangeX = m_maxX - m_minX;
    float rangeY = m_maxY - m_minY;
    float rangeZ = m_maxZ - m_minZ;
    float maxRange = rangeX;
    if (rangeY > maxRange) maxRange = rangeY;
    if (rangeZ > maxRange) maxRange = rangeZ;
    if (maxRange < 0.001f) maxRange = 1.0f;

    float cameraDistance = maxRange * 2.0f;
    if (cameraDistance < 5.0f) cameraDistance = 5.0f;

    float tx = (m_minX + m_maxX) * 0.5f + panX;
    float ty = (m_minY + m_maxY) * 0.5f + panY;
    float tz = (m_minZ + m_maxZ) * 0.5f;

    float cx = tx + vx * cameraDistance;
    float cy = ty + vy * cameraDistance;
    float cz = tz + vz * cameraDistance;

    static int viewLogCounter = 0;
    if (viewLogCounter++ % 60 == 0) {
        Logger::Instance().Info("PreviewRenderer: ViewMatrix target = (" +
            std::to_string(tx) + ", " + std::to_string(ty) + ", " + std::to_string(tz) +
            ") bbox center = (" + std::to_string((m_minX + m_maxX) * 0.5f) + ", " +
            std::to_string((m_minY + m_maxY) * 0.5f) + ", " + std::to_string((m_minZ + m_maxZ) * 0.5f) +
            ") maxRange=" + std::to_string(maxRange) +
            " playing=" + std::to_string(m_animPlaying) +
            " yaw=" + std::to_string(yaw) + " pitch=" + std::to_string(pitch) +
            " viewDir=(" + std::to_string(vx) + "," + std::to_string(vy) + "," + std::to_string(vz) + ")" +
            " cameraPos=(" + std::to_string(cx) + "," + std::to_string(cy) + "," + std::to_string(cz) + ")");
    }

    float fx = tx - cx, fy = ty - cy, fz = tz - cz;
    float flen = sqrtf(fx*fx + fy*fy + fz*fz);
    if (flen < 1e-6f) { fx = 0.0f; fy = 0.0f; fz = -1.0f; flen = 1.0f; }
    fx /= flen; fy /= flen; fz /= flen;

    float upX = 0.0f, upY = 1.0f, upZ = 0.0f;
    float dotFU = fx * upX + fy * upY + fz * upZ;

    float rx, ry, rz;
    if (fabsf(dotFU) > 0.999f) {
        rx = -sinf(yawRad);
        ry = 0.0f;
        rz = cosf(yawRad);
        float rlen = sqrtf(rx*rx + rz*rz);
        if (rlen < 1e-6f) { rx = 1.0f; rz = 0.0f; rlen = 1.0f; }
        else { rx /= rlen; rz /= rlen; }
    } else {
        rx = upY*fz - upZ*fy;
        ry = upZ*fx - upX*fz;
        rz = upX*fy - upY*fx;
        float rlen = sqrtf(rx*rx + ry*ry + rz*rz);
        if (rlen < 1e-6f) { rx = 1.0f; ry = 0.0f; rz = 0.0f; rlen = 1.0f; }
        rx /= rlen; ry /= rlen; rz /= rlen;
    }

    float ux = fy*rz - fz*ry;
    float uy = fz*rx - fx*rz;
    float uz = fx*ry - fy*rx;

    float dotR = rx*cx + ry*cy + rz*cz;
    float dotU = ux*cx + uy*cy + uz*cz;
    float dotF = fx*cx + fy*cy + fz*cz;

    memset(outView16, 0, 16 * sizeof(float));
    outView16[0]  = rx;   outView16[4]  = ux;   outView16[8]  = -fx;  outView16[12] = -dotR;
    outView16[1]  = ry;   outView16[5]  = uy;   outView16[9]  = -fy;  outView16[13] = -dotU;
    outView16[2]  = rz;   outView16[6]  = uz;   outView16[10] = -fz;  outView16[14] =  dotF;
    outView16[3]  = 0.0f; outView16[7]  = 0.0f; outView16[11] = 0.0f; outView16[15] = 1.0f;
}

void PreviewRenderer::ComputeOrthoMatrix(float* outProj16, float zoom) {
    float rangeX = m_maxX - m_minX;
    float rangeY = m_maxY - m_minY;
    float rangeZ = m_maxZ - m_minZ;
    float maxRange = rangeX;
    if (rangeY > maxRange) maxRange = rangeY;
    if (rangeZ > maxRange) maxRange = rangeZ;
    if (maxRange < 0.001f) maxRange = 1.0f;

    float cameraDistance = maxRange * 2.0f;
    if (cameraDistance < 5.0f) cameraDistance = 5.0f;

    float halfExtent = maxRange * 0.7f * zoom;

    float left = -halfExtent, right = halfExtent;
    float bottom = -halfExtent, top = halfExtent;
    float n = cameraDistance - maxRange * 1.5f;
    float f = cameraDistance + maxRange * 1.5f;
    if (n <= 0.0f) n = 0.1f;
    if (f <= n) f = n + 1.0f;

    float rl = right - left, tb = top - bottom, fn = f - n;
    memset(outProj16, 0, 16 * sizeof(float));
    outProj16[0]  = 2.0f / rl;
    outProj16[5]  = 2.0f / tb;
    outProj16[10] = -2.0f / fn;
    outProj16[12] = -(right + left) / rl;
    outProj16[13] = -(top + bottom) / tb;
    outProj16[14] = -(f + n) / fn;
    outProj16[15] = 1.0f;
}

void PreviewRenderer::Render(float cameraYaw, float cameraPitch, float brightness, float zoom, float panX, float panY) {
    if (!m_meshLoaded || !m_shaderProgram || m_subMeshes.empty()) return;

    glad_glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glad_glViewport(0, 0, m_width, m_height);
    glad_glClearColor(0.12f, 0.12f, 0.18f, 1.0f);
    glad_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glad_glEnable(GL_DEPTH_TEST);
    glad_glDepthFunc(GL_LESS);

    glad_glUseProgram(m_shaderProgram);

    float model[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    float view[16], proj[16];

    ComputeViewMatrix(cameraYaw, cameraPitch, view, panX, panY);
    ComputeOrthoMatrix(proj, zoom);

    int uModel = (int)glad_glGetUniformLocation(m_shaderProgram, "uModel");
    int uView  = (int)glad_glGetUniformLocation(m_shaderProgram, "uView");
    int uProj  = (int)glad_glGetUniformLocation(m_shaderProgram, "uProj");
    int uLightDir = (int)glad_glGetUniformLocation(m_shaderProgram, "uLightDir");
    int uCameraPos = (int)glad_glGetUniformLocation(m_shaderProgram, "uCameraPos");
    int uDiffuseMap = (int)glad_glGetUniformLocation(m_shaderProgram, "uDiffuseMap");
    int uHasTexture = (int)glad_glGetUniformLocation(m_shaderProgram, "uHasTexture");
    int uDiffuseColor = (int)glad_glGetUniformLocation(m_shaderProgram, "uDiffuseColor");
    int uBrightness = (int)glad_glGetUniformLocation(m_shaderProgram, "uBrightness");

    glad_glUniformMatrix4fv(uModel, 1, GL_FALSE, model);
    glad_glUniformMatrix4fv(uView, 1, GL_FALSE, view);
    glad_glUniformMatrix4fv(uProj, 1, GL_FALSE, proj);
    glad_glUniform1f(uBrightness, brightness);

    float yawRad = cameraYaw * 3.14159265f / 180.0f;
    float pitchRad = cameraPitch * 3.14159265f / 180.0f;
    float vx = cosf(pitchRad) * cosf(yawRad);
    float vy = sinf(pitchRad);
    float vz = cosf(pitchRad) * sinf(yawRad);

    float rangeX = m_maxX - m_minX;
    float rangeY = m_maxY - m_minY;
    float rangeZ = m_maxZ - m_minZ;
    float maxRange = rangeX;
    if (rangeY > maxRange) maxRange = rangeY;
    if (rangeZ > maxRange) maxRange = rangeZ;
    if (maxRange < 0.001f) maxRange = 1.0f;

    float cameraDistance = maxRange * 2.0f;
    if (cameraDistance < 5.0f) cameraDistance = 5.0f;

    float camX = (m_minX + m_maxX) * 0.5f + panX + vx * cameraDistance;
    float camY = (m_minY + m_maxY) * 0.5f + panY + vy * cameraDistance;
    float camZ = (m_minZ + m_maxZ) * 0.5f + vz * cameraDistance;

    glad_glUniform3f(uCameraPos, camX, camY, camZ);
    glad_glUniform3f(uLightDir, 0.5f, 0.8f, 0.3f);

    for (const auto& sm : m_subMeshes) {
        if (sm.hasTexture) {
            glad_glActiveTexture(GL_TEXTURE0);
            glad_glBindTexture(GL_TEXTURE_2D, sm.textureObj);
            glad_glUniform1i(uDiffuseMap, 0);
            glad_glUniform1i(uHasTexture, 1);
        } else {
            glad_glUniform1i(uHasTexture, 0);
            glad_glUniform3f(uDiffuseColor, sm.diffuseColor[0], sm.diffuseColor[1], sm.diffuseColor[2]);
        }

        glad_glBindVertexArray(sm.vao);
        glad_glDrawElements(GL_TRIANGLES, sm.indexCount, GL_UNSIGNED_INT, nullptr);
    }

    glad_glBindVertexArray(0);
    glad_glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static unsigned int LoadTextureFromFile(const std::string& texAbsPath) {
    std::string safeTexPath = UnicodePath::GetFBXSafePath(texAbsPath);
    int tw, th, tc;
    unsigned char* imgData = stbi_load(safeTexPath.c_str(), &tw, &th, &tc, 4);
    if (!imgData) {
        Logger::Instance().Warn("PreviewRenderer: Failed to load texture: " + texAbsPath);
        UnicodePath::CleanupTempFBX(safeTexPath);
        return 0;
    }

    unsigned int texObj = 0;
    glad_glGenTextures(1, &texObj);
    glad_glBindTexture(GL_TEXTURE_2D, texObj);
    glad_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, imgData);
    glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glad_glBindTexture(GL_TEXTURE_2D, 0);
    stbi_image_free(imgData);
    UnicodePath::CleanupTempFBX(safeTexPath);

    Logger::Instance().Info("PreviewRenderer: Loaded texture " + texAbsPath +
                 " (" + std::to_string(tw) + "x" + std::to_string(th) + ")");
    return texObj;
}

static std::string ResolveTexturePath(const std::string& texRelPath, const std::string& fbxDir) {
    if (texRelPath.empty()) return "";

    std::string texAbsPath;
    if (texRelPath.find(':') != std::string::npos || texRelPath.find('/') == 0 || texRelPath.find('\\') == 0) {
        texAbsPath = texRelPath;
    } else {
        texAbsPath = fbxDir + "\\" + texRelPath;
    }

    if (UnicodePath::FileExists(texAbsPath)) return texAbsPath;

    std::string texName = texRelPath;
    size_t lastSep = texName.find_last_of("/\\");
    if (lastSep != std::string::npos) texName = texName.substr(lastSep + 1);

    texAbsPath = fbxDir + "\\" + texName;
    if (UnicodePath::FileExists(texAbsPath)) return texAbsPath;

    std::string fbxDirBase = fbxDir;
    size_t dotPos = fbxDirBase.find_last_of("\\/");
    while (dotPos != std::string::npos) {
        std::string parentDir = fbxDirBase.substr(0, dotPos);
        std::string testPath = parentDir + "\\" + texName;
        if (UnicodePath::FileExists(testPath)) return testPath;

        std::string fbmPath = parentDir + "\\" + fbxDirBase.substr(dotPos + 1) + ".fbm\\" + texName;
        if (UnicodePath::FileExists(fbmPath)) return fbmPath;

        fbxDirBase = parentDir;
        dotPos = fbxDirBase.find_last_of("\\/");
    }

    return "";
}

static void GetMaterialColor(fbxsdk::FbxSurfaceMaterial* mat, float* r, float* g, float* b) {
    *r = 0.7f; *g = 0.55f; *b = 0.45f;
    if (!mat) return;

    fbxsdk::FbxProperty prop = mat->FindProperty(fbxsdk::FbxSurfaceMaterial::sDiffuse);
    if (prop.IsValid()) {
        fbxsdk::FbxDouble3 color = prop.Get<fbxsdk::FbxDouble3>();
        *r = (float)color[0];
        *g = (float)color[1];
        *b = (float)color[2];
    }
}

static unsigned int LoadMaterialTexture(fbxsdk::FbxSurfaceMaterial* mat, const std::string& fbxDir) {
    if (!mat) return 0;

    fbxsdk::FbxProperty prop = mat->FindProperty(fbxsdk::FbxSurfaceMaterial::sDiffuse);
    if (!prop.IsValid()) return 0;

    int texCount = prop.GetSrcObjectCount<fbxsdk::FbxTexture>();
    for (int ti = 0; ti < texCount; ++ti) {
        auto* fbxTex = prop.GetSrcObject<fbxsdk::FbxTexture>(ti);
        if (!fbxTex) continue;

        auto* fileTex = fbxsdk::FbxCast<fbxsdk::FbxFileTexture>(fbxTex);
        if (!fileTex) continue;

        std::string texRelPath = fileTex->GetFileName();
        std::string texAbsPath = ResolveTexturePath(texRelPath, fbxDir);
        if (!texAbsPath.empty()) {
            return LoadTextureFromFile(texAbsPath);
        }
    }
    return 0;
}

static void FbxAMatrixToFloat16(const fbxsdk::FbxAMatrix& mat, float* out16) {
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out16[r * 4 + c] = (float)mat.Get(r, c);
        }
    }
}

void PreviewRenderer::SetAnimCurrentTime(float t) {
    if (m_animDuration > 0.0f) {
        m_animCurrentTime = fmodf(t, m_animDuration);
        if (m_animCurrentTime < 0.0f) m_animCurrentTime += m_animDuration;
        m_animNeedsSkinUpdate = true;
    }
}

void PreviewRenderer::SetShowBindPose(bool show) {
    if (m_showBindPose == show) return;
    m_showBindPose = show;
    Logger::Instance().Info("PreviewRenderer: ShowBindPose = " + std::to_string(m_showBindPose));
    if (m_showBindPose) {
        // Restore vertices to bind pose (T-pose)
        for (auto& sm : m_subMeshes) {
            if (!sm.verticesOriginal.empty()) {
                sm.verticesCPU = sm.verticesOriginal;
                glad_glBindBuffer(GL_ARRAY_BUFFER, sm.vbo);
                glad_glBufferData(GL_ARRAY_BUFFER,
                    sm.verticesCPU.size() * sizeof(float),
                    sm.verticesCPU.data(), GL_DYNAMIC_DRAW);
            }
        }
        Logger::Instance().Info("PreviewRenderer: Restored to bind pose (T-pose)");
    } else {
        // Re-apply animation skinning at current time
        m_animNeedsSkinUpdate = true;
        Logger::Instance().Info("PreviewRenderer: Switching back to anim pose at time=" +
            std::to_string(m_animCurrentTime));
    }
}

void PreviewRenderer::UpdateAnimation(float deltaTime) {
    if (!m_hasAnimation || !m_fbxScene || m_skinData.bones.empty()) return;

    // In bind pose mode, skip animation update entirely
    if (m_showBindPose) return;

    if (m_animPlaying) {
        m_animCurrentTime += deltaTime * m_animSpeed;
        if (m_animCurrentTime >= m_animDuration) {
            m_animCurrentTime = fmodf(m_animCurrentTime, m_animDuration);
        }
    } else if (!m_animNeedsSkinUpdate) {
        // Keep current skinned pose when paused (don't restore to bind pose,
        // because bind pose may face a different direction than animated pose)
        return;
    }

    m_animNeedsSkinUpdate = false;

    fbxsdk::FbxTime fbxTime;
    fbxTime.SetSecondDouble(m_animStartTime + m_animCurrentTime);

    std::vector<fbxsdk::FbxAMatrix> boneWorldMatrices(m_skinData.bones.size());
    for (size_t i = 0; i < m_skinData.bones.size(); ++i) {
        if (m_skinData.bones[i].node) {
            boneWorldMatrices[i] = m_skinData.bones[i].node->EvaluateGlobalTransform(fbxTime);
        }
    }

    if (m_rootBoneIndex >= 0) {
        fbxsdk::FbxVector4 curPos = boneWorldMatrices[m_rootBoneIndex].GetT();
        m_rootBoneOffsetX = (float)curPos[0] - m_rootBoneBindX;
        m_rootBoneOffsetY = (float)curPos[1] - m_rootBoneBindY;
        m_rootBoneOffsetZ = (float)curPos[2] - m_rootBoneBindZ;
        static int logCounter = 0;
        if (logCounter++ % 60 == 0) {
            Logger::Instance().Info("PreviewRenderer: RootBone offset(cm) = (" +
                std::to_string(m_rootBoneOffsetX) + ", " +
                std::to_string(m_rootBoneOffsetY) + ", " +
                std::to_string(m_rootBoneOffsetZ) + ") offset(m) = (" +
                std::to_string(m_rootBoneOffsetX * m_unitScale) + ", " +
                std::to_string(m_rootBoneOffsetY * m_unitScale) + ", " +
                std::to_string(m_rootBoneOffsetZ * m_unitScale) +
                ") playing=" + std::to_string(m_animPlaying));
        }
    } else {
        m_rootBoneOffsetX = 0.0f;
        m_rootBoneOffsetY = 0.0f;
        m_rootBoneOffsetZ = 0.0f;
    }

    float crossfadeDur = std::min(0.15f, m_animDuration * 0.1f);
    if (m_animPlaying && m_animDuration > crossfadeDur && m_animCurrentTime > m_animDuration - crossfadeDur) {
        float alpha = (m_animCurrentTime - (m_animDuration - crossfadeDur)) / crossfadeDur;

        fbxsdk::FbxTime fbxTime0;
        fbxTime0.SetSecondDouble(m_animStartTime);

        for (size_t i = 0; i < m_skinData.bones.size(); ++i) {
            if (!m_skinData.bones[i].node) continue;
            fbxsdk::FbxAMatrix mat0 = m_skinData.bones[i].node->EvaluateGlobalTransform(fbxTime0);

            fbxsdk::FbxVector4 tEnd = boneWorldMatrices[i].GetT();
            fbxsdk::FbxVector4 t0 = mat0.GetT();
            fbxsdk::FbxVector4 blendT = tEnd * (1.0 - alpha) + t0 * alpha;

            fbxsdk::FbxQuaternion qEnd = boneWorldMatrices[i].GetQ();
            fbxsdk::FbxQuaternion q0 = mat0.GetQ();
            fbxsdk::FbxQuaternion blendQ = qEnd.Slerp(q0, alpha);

            fbxsdk::FbxVector4 sEnd = boneWorldMatrices[i].GetS();
            fbxsdk::FbxVector4 s0 = mat0.GetS();
            fbxsdk::FbxVector4 blendS = sEnd * (1.0 - alpha) + s0 * alpha;

            boneWorldMatrices[i].SetT(blendT);
            boneWorldMatrices[i].SetQ(blendQ);
            boneWorldMatrices[i].SetS(blendS);
        }
    }

    ApplySkinning(boneWorldMatrices);
}

void PreviewRenderer::ApplySkinning(const std::vector<fbxsdk::FbxAMatrix>& boneWorldMatrices) {
    if (m_skinData.vertexWeights.empty() || m_skinData.originalPositions.empty()) return;
    if (s_bindWorldMatrices.empty()) return;

    int vertexCount = (int)m_skinData.vertexWeights.size();
    int boneCount = (int)m_skinData.bones.size();

    std::vector<fbxsdk::FbxAMatrix> skinTransforms(boneCount);
    for (int b = 0; b < boneCount; ++b) {
        skinTransforms[b] = boneWorldMatrices[b] * s_bindWorldMatrices[b].Inverse() * s_meshBindMatrix;
    }

    for (auto& sm : m_subMeshes) {
        if (sm.verticesCPU.empty() || sm.cpIndices.empty() || sm.verticesOriginal.empty()) continue;
        int vCount = (int)sm.verticesCPU.size() / kFloatsPerVertex;
        bool vboChanged = false;

        for (int i = 0; i < vCount; ++i) {
            int cpIdx = sm.cpIndices[i];
            if (cpIdx < 0 || cpIdx >= vertexCount) continue;

            const auto& vw = m_skinData.vertexWeights[cpIdx];
            float px = 0, py = 0, pz = 0;
            float nx = 0, ny = 0, nz = 0;

            float origPosX = m_skinData.originalPositions[cpIdx * 3];
            float origPosY = m_skinData.originalPositions[cpIdx * 3 + 1];
            float origPosZ = m_skinData.originalPositions[cpIdx * 3 + 2];

            float origNormX = sm.verticesOriginal[i * kFloatsPerVertex + 3];
            float origNormY = sm.verticesOriginal[i * kFloatsPerVertex + 4];
            float origNormZ = sm.verticesOriginal[i * kFloatsPerVertex + 5];

            for (int w = 0; w < 4; ++w) {
                int bi = vw.boneIndex[w];
                float wt = vw.weight[w];
                if (bi < 0 || bi >= boneCount || wt < 0.001f) continue;

                fbxsdk::FbxVector4 origPos(origPosX, origPosY, origPosZ, 1.0);
                fbxsdk::FbxVector4 transformed = skinTransforms[bi].MultT(origPos);
                px += wt * (float)transformed[0];
                py += wt * (float)transformed[1];
                pz += wt * (float)transformed[2];

                fbxsdk::FbxVector4 origNorm(origNormX, origNormY, origNormZ, 0.0);
                fbxsdk::FbxVector4 tNorm = skinTransforms[bi].MultT(origNorm);
                nx += wt * (float)tNorm[0];
                ny += wt * (float)tNorm[1];
                nz += wt * (float)tNorm[2];
            }

            // Apply unit scale: skinning is in scene units (e.g. cm), but mesh vertices are in meters
            px *= m_unitScale;
            py *= m_unitScale;
            pz *= m_unitScale;

            // Subtract root bone offset so character stays centered during animation
            // (camera stays fixed at original bbox center instead of following root bone)
            px -= m_rootBoneOffsetX * m_unitScale;
            py -= m_rootBoneOffsetY * m_unitScale;
            pz -= m_rootBoneOffsetZ * m_unitScale;

            sm.verticesCPU[i * kFloatsPerVertex + 0] = px;
            sm.verticesCPU[i * kFloatsPerVertex + 1] = py;
            sm.verticesCPU[i * kFloatsPerVertex + 2] = pz;

            // Track skinned vertex range for debugging
            static float skinMinX = 1e30f, skinMaxX = -1e30f;
            static float skinMinY = 1e30f, skinMaxY = -1e30f;
            static int skinFrameCount = 0;
            skinMinX = std::min(skinMinX, px); skinMaxX = std::max(skinMaxX, px);
            skinMinY = std::min(skinMinY, py); skinMaxY = std::max(skinMaxY, py);
            skinFrameCount++;
            if (skinFrameCount >= vCount) {
                static int skinLogCounter = 0;
                if (skinLogCounter++ % 60 == 0) {
                    Logger::Instance().Info("PreviewRenderer: Skinned vertex range X=[" +
                        std::to_string(skinMinX) + "," + std::to_string(skinMaxX) +
                        "] Y=[" + std::to_string(skinMinY) + "," + std::to_string(skinMaxY) + "]");
                }
                skinMinX = 1e30f; skinMaxX = -1e30f;
                skinMinY = 1e30f; skinMaxY = -1e30f;
                skinFrameCount = 0;
            }
            float nlen = sqrtf(nx*nx + ny*ny + nz*nz);
            if (nlen > 1e-6f) { nx /= nlen; ny /= nlen; nz /= nlen; }
            sm.verticesCPU[i * kFloatsPerVertex + 3] = nx;
            sm.verticesCPU[i * kFloatsPerVertex + 4] = ny;
            sm.verticesCPU[i * kFloatsPerVertex + 5] = nz;
            vboChanged = true;
        }

        if (vboChanged) {
            glad_glBindBuffer(GL_ARRAY_BUFFER, sm.vbo);
            glad_glBufferData(GL_ARRAY_BUFFER,
                sm.verticesCPU.size() * sizeof(float),
                sm.verticesCPU.data(), GL_DYNAMIC_DRAW);
        }
    }
}

void PreviewRenderer::ComputeAnimationBBox() {
    if (!m_hasAnimation || !m_fbxScene || m_skinData.bones.empty() || s_bindWorldMatrices.empty()) return;

    m_animMinX = m_origMinX; m_animMaxX = m_origMaxX;
    m_animMinY = m_origMinY; m_animMaxY = m_origMaxY;
    m_animMinZ = m_origMinZ; m_animMaxZ = m_origMaxZ;

    int boneCount = (int)m_skinData.bones.size();
    int vertexCount = (int)m_skinData.vertexWeights.size();
    if (vertexCount == 0) return;

    int sampleCount = std::min(60, std::max(10, (int)(m_animDuration * 30)));
    float step = m_animDuration / sampleCount;

    for (int s = 0; s <= sampleCount; ++s) {
        float t = s * step;
        fbxsdk::FbxTime fbxTime;
        fbxTime.SetSecondDouble(m_animStartTime + t);

        std::vector<fbxsdk::FbxAMatrix> boneWorldMatrices(boneCount);
        for (int b = 0; b < boneCount; ++b) {
            if (m_skinData.bones[b].node) {
                boneWorldMatrices[b] = m_skinData.bones[b].node->EvaluateGlobalTransform(fbxTime);
            }
        }

        // Compute root bone offset for this sample
        float rootOffX = 0, rootOffY = 0, rootOffZ = 0;
        if (m_rootBoneIndex >= 0) {
            fbxsdk::FbxVector4 curPos = boneWorldMatrices[m_rootBoneIndex].GetT();
            rootOffX = (float)curPos[0] - m_rootBoneBindX;
            rootOffY = (float)curPos[1] - m_rootBoneBindY;
            rootOffZ = (float)curPos[2] - m_rootBoneBindZ;
        }

        std::vector<fbxsdk::FbxAMatrix> skinTransforms(boneCount);
        for (int b = 0; b < boneCount; ++b) {
            skinTransforms[b] = boneWorldMatrices[b] * s_bindWorldMatrices[b].Inverse() * s_meshBindMatrix;
        }

        for (int cpIdx = 0; cpIdx < vertexCount; ++cpIdx) {
            const auto& vw = m_skinData.vertexWeights[cpIdx];
            float px = 0, py = 0, pz = 0;

            float origPosX = m_skinData.originalPositions[cpIdx * 3];
            float origPosY = m_skinData.originalPositions[cpIdx * 3 + 1];
            float origPosZ = m_skinData.originalPositions[cpIdx * 3 + 2];

            for (int w = 0; w < 4; ++w) {
                int bi = vw.boneIndex[w];
                float wt = vw.weight[w];
                if (bi < 0 || bi >= boneCount || wt < 0.001f) continue;

                fbxsdk::FbxVector4 origPos(origPosX, origPosY, origPosZ, 1.0);
                fbxsdk::FbxVector4 transformed = skinTransforms[bi].MultT(origPos);
                px += wt * (float)transformed[0];
                py += wt * (float)transformed[1];
                pz += wt * (float)transformed[2];
            }

            // Apply unit scale (same as ApplySkinning does)
            px *= m_unitScale;
            py *= m_unitScale;
            pz *= m_unitScale;

            m_animMinX = std::min(m_animMinX, px); m_animMaxX = std::max(m_animMaxX, px);
            m_animMinY = std::min(m_animMinY, py); m_animMaxY = std::max(m_animMaxY, py);
            m_animMinZ = std::min(m_animMinZ, pz); m_animMaxZ = std::max(m_animMaxZ, pz);
        }
    }

    m_animBBoxComputed = true;
    Logger::Instance().Info("PreviewRenderer: Animation BBox ["
        + std::to_string(m_animMinX) + "," + std::to_string(m_animMinY) + "," + std::to_string(m_animMinZ)
        + "] to [" + std::to_string(m_animMaxX) + "," + std::to_string(m_animMaxY) + "," + std::to_string(m_animMaxZ) + "]");
}

bool PreviewRenderer::LoadFromFBX(const std::string& fbxPath) {
    CleanupMesh();

    m_minX = m_minY = m_minZ = 1e30f;
    m_maxX = m_maxY = m_maxZ = -1e30f;

    m_fbxManager = fbxsdk::FbxManager::Create();
    if (!m_fbxManager) return false;

    auto* ios = fbxsdk::FbxIOSettings::Create(m_fbxManager, IOSROOT);
    m_fbxManager->SetIOSettings(ios);

    m_fbxScene = fbxsdk::FbxScene::Create(m_fbxManager, "");
    auto* importer = fbxsdk::FbxImporter::Create(m_fbxManager, "");

    std::string safePath = UnicodePath::GetFBXSafePath(fbxPath);
    bool loaded = importer->Initialize(safePath.c_str(), -1, m_fbxManager->GetIOSettings());

    if (!loaded) {
        importer->Destroy();
        m_fbxScene->Destroy(); m_fbxScene = nullptr;
        ios->Destroy();
        m_fbxManager->Destroy(); m_fbxManager = nullptr;
        return false;
    }

    importer->Import(m_fbxScene);
    UnicodePath::CleanupTempFBX(safePath);
    importer->Destroy();

    // Compute unit scale factor: FBX SDK auto-converts mesh vertices to meters,
    // but bone transforms remain in original units. We need to scale skinning results.
    {
        fbxsdk::FbxSystemUnit sceneUnit = m_fbxScene->GetGlobalSettings().GetSystemUnit();
        // ScaleFactor: 1.0 = cm, 100.0 = m. GetMeterFactor = ScaleFactor / 100.0
        m_unitScale = (float)sceneUnit.GetScaleFactor() / 100.0f;
        Logger::Instance().Info("PreviewRenderer: FBX unit scale = " + std::to_string(m_unitScale) +
            " (scaleFactor=" + std::to_string((float)sceneUnit.GetScaleFactor()) + ")");
    }

    fbxsdk::FbxGeometryConverter converter(m_fbxManager);
    converter.Triangulate(m_fbxScene, true);

    std::string fbxDir;
    {
        std::wstring wFbxPath = UnicodePath::Utf8ToWide(fbxPath);
        fs::path p(wFbxPath);
        fbxDir = UnicodePath::WideToUtf8(p.parent_path().wstring());
    }

    fbxsdk::FbxAnimStack* animStack = m_fbxScene->GetCurrentAnimationStack();
    if (!animStack) {
        for (int i = 0; i < m_fbxScene->GetSrcObjectCount<fbxsdk::FbxAnimStack>(); ++i) {
            animStack = m_fbxScene->GetSrcObject<fbxsdk::FbxAnimStack>(i);
            if (animStack) break;
        }
    }

    if (animStack) {
        fbxsdk::FbxTakeInfo* takeInfo = m_fbxScene->GetTakeInfo(animStack->GetName());
        if (takeInfo) {
            fbxsdk::FbxTime startTime = takeInfo->mLocalTimeSpan.GetStart();
            fbxsdk::FbxTime endTime = takeInfo->mLocalTimeSpan.GetStop();
            m_animStartTime = (float)startTime.GetSecondDouble();
            m_animDuration = (float)(endTime.GetSecondDouble() - startTime.GetSecondDouble());
            if (m_animDuration > 0.0f) {
                m_hasAnimation = true;
                m_animCurrentTime = 0.0f;
                m_animPlaying = false;
                Logger::Instance().Info("PreviewRenderer: Animation found, duration=" +
                    std::to_string(m_animDuration) + "s");
            }
        }
    }

    int totalVertices = 0, totalTriangles = 0;
    int meshIndex = 0;

    std::function<void(fbxsdk::FbxNode*)> processNode;
    processNode = [&](fbxsdk::FbxNode* node) {
        if (!node) return;
        auto* mesh = node->GetMesh();
        if (mesh) {
            int polyCount = mesh->GetPolygonCount();
            auto* normalElement = mesh->GetElementNormal();
            auto* uvElement = mesh->GetElementUV();
            int materialCount = node->GetMaterialCount();

            if (normalElement) {
                const char* mapMode = "unknown";
                if (normalElement->GetMappingMode() == fbxsdk::FbxLayerElement::eByPolygonVertex) mapMode = "eByPolygonVertex";
                else if (normalElement->GetMappingMode() == fbxsdk::FbxLayerElement::eByControlPoint) mapMode = "eByControlPoint";
                Logger::Instance().Info("PreviewRenderer: Mesh '" + std::string(node->GetName()) + "' normal mapping: " + mapMode);
            }

            int ctrlPointCount = mesh->GetControlPointsCount();
            fbxsdk::FbxVector4* ctrlPoints = mesh->GetControlPoints();

            auto* matElement = mesh->GetElementMaterial();
            std::vector<int> polyMaterialIdx(polyCount, 0);
            if (matElement) {
                for (int p = 0; p < polyCount; ++p) {
                    int matIdx = matElement->GetIndexArray().GetAt(p);
                    polyMaterialIdx[p] = (matIdx >= 0) ? matIdx : 0;
                }
            }

            int maxMatIdx = 0;
            for (int p = 0; p < polyCount; ++p) {
                if (polyMaterialIdx[p] > maxMatIdx) maxMatIdx = polyMaterialIdx[p];
            }
            int numGroups = maxMatIdx + 1;

            int skinCount = mesh->GetDeformerCount(fbxsdk::FbxDeformer::eSkin);
            bool hasSkin = (skinCount > 0 && meshIndex == 0);

            if (hasSkin) {
                fbxsdk::FbxSkin* skin = static_cast<fbxsdk::FbxSkin*>(mesh->GetDeformer(0, fbxsdk::FbxDeformer::eSkin));
                if (skin) {
                    int clusterCount = skin->GetClusterCount();
                    Logger::Instance().Info("PreviewRenderer: Found skin with " + std::to_string(clusterCount) + " clusters");

                    fbxsdk::FbxCluster* firstCluster = skin->GetCluster(0);
                    if (firstCluster) {
                        firstCluster->GetTransformMatrix(s_meshBindMatrix);
                    }

                    m_skinData.vertexWeights.resize(ctrlPointCount);
                    m_skinData.originalPositions.resize(ctrlPointCount * 3);
                    m_skinData.originalNormals.resize(ctrlPointCount * 3);

                    for (int cpIdx = 0; cpIdx < ctrlPointCount; ++cpIdx) {
                        m_skinData.originalPositions[cpIdx * 3] = (float)ctrlPoints[cpIdx][0];
                        m_skinData.originalPositions[cpIdx * 3 + 1] = (float)ctrlPoints[cpIdx][1];
                        m_skinData.originalPositions[cpIdx * 3 + 2] = (float)ctrlPoints[cpIdx][2];
                    }

                    if (normalElement && normalElement->GetMappingMode() == fbxsdk::FbxLayerElement::eByControlPoint) {
                        for (int cpIdx = 0; cpIdx < ctrlPointCount; ++cpIdx) {
                            fbxsdk::FbxVector4 n(0, 1, 0, 0);
                            if (normalElement->GetReferenceMode() == fbxsdk::FbxLayerElement::eDirect) {
                                if (cpIdx < normalElement->GetDirectArray().GetCount())
                                    n = normalElement->GetDirectArray().GetAt(cpIdx);
                            } else if (normalElement->GetReferenceMode() == fbxsdk::FbxLayerElement::eIndexToDirect) {
                                if (cpIdx < normalElement->GetIndexArray().GetCount()) {
                                    int id = normalElement->GetIndexArray().GetAt(cpIdx);
                                    if (id >= 0 && id < normalElement->GetDirectArray().GetCount())
                                        n = normalElement->GetDirectArray().GetAt(id);
                                }
                            }
                            m_skinData.originalNormals[cpIdx * 3] = (float)n[0];
                            m_skinData.originalNormals[cpIdx * 3 + 1] = (float)n[1];
                            m_skinData.originalNormals[cpIdx * 3 + 2] = (float)n[2];
                        }
                    }

                    for (int ci = 0; ci < clusterCount; ++ci) {
                        fbxsdk::FbxCluster* cluster = skin->GetCluster(ci);
                        if (!cluster) continue;
                        fbxsdk::FbxNode* linkNode = cluster->GetLink();
                        if (!linkNode) continue;

                        std::string boneName = linkNode->GetName();
                        int boneIdx = (int)m_skinData.bones.size();

                        auto it = m_skinData.boneNameToIndex.find(boneName);
                        if (it == m_skinData.boneNameToIndex.end()) {
                            PreviewBone bone;
                            bone.name = boneName;
                            bone.node = linkNode;
                            fbxsdk::FbxAMatrix bindMat;
                            cluster->GetTransformLinkMatrix(bindMat);
                            s_bindWorldMatrices.push_back(bindMat);
                            m_skinData.bones.push_back(bone);
                            m_skinData.boneNameToIndex[boneName] = boneIdx;
                        } else {
                            boneIdx = it->second;
                        }

                        int* indices = cluster->GetControlPointIndices();
                        double* weights = cluster->GetControlPointWeights();
                        int idxCount = cluster->GetControlPointIndicesCount();

                        for (int wi = 0; wi < idxCount; ++wi) {
                            int cpIdx = indices[wi];
                            if (cpIdx < 0 || cpIdx >= ctrlPointCount) continue;
                            float w = (float)weights[wi];
                            if (w < 0.001f) continue;

                            auto& vw = m_skinData.vertexWeights[cpIdx];
                            int slot = -1;
                            float minW = w;
                            for (int s = 0; s < 4; ++s) {
                                if (vw.boneIndex[s] < 0) { slot = s; break; }
                                if (vw.weight[s] < minW) { minW = vw.weight[s]; slot = s; }
                            }
                            if (slot >= 0 && w > vw.weight[slot]) {
                                vw.boneIndex[slot] = boneIdx;
                                vw.weight[slot] = w;
                            }
                        }
                    }

                    for (auto& vw : m_skinData.vertexWeights) {
                        float total = 0.0f;
                        for (int s = 0; s < 4; ++s) {
                            if (vw.boneIndex[s] < 0) { vw.boneIndex[s] = 0; vw.weight[s] = 0; }
                            total += vw.weight[s];
                        }
                        if (total > 0.0f) {
                            for (int s = 0; s < 4; ++s) vw.weight[s] /= total;
                        }
                    }

                    Logger::Instance().Info("PreviewRenderer: Skin data loaded, " +
                        std::to_string(m_skinData.bones.size()) + " bones, " +
                        std::to_string(ctrlPointCount) + " control points");

                    // Find root bone for in-place animation (subtract root translation so character stays centered)
                    for (int bi = 0; bi < (int)m_skinData.bones.size() && m_rootBoneIndex < 0; ++bi) {
                        const std::string& bname = m_skinData.bones[bi].name;
                        // Substring match to handle prefixes like "mixamorig:", "CC_Base_", etc.
                        if (bname.find("Hips") != std::string::npos ||
                            bname.find("Pelvis") != std::string::npos ||
                            bname == "Root" || bname == "root" ||
                            bname == "Bip01" || bname == "Bip01_Pelvis") {
                            m_rootBoneIndex = bi;
                            fbxsdk::FbxVector4 bindPos = s_bindWorldMatrices[bi].GetT();
                            m_rootBoneBindX = (float)bindPos[0];
                            m_rootBoneBindY = (float)bindPos[1];
                            m_rootBoneBindZ = (float)bindPos[2];
                            Logger::Instance().Info("PreviewRenderer: Root bone found: " + bname +
                                " at bind (" + std::to_string(m_rootBoneBindX) + ", " +
                                std::to_string(m_rootBoneBindY) + ", " + std::to_string(m_rootBoneBindZ) + ")");
                        }
                    }
                    if (m_rootBoneIndex < 0 && !m_skinData.bones.empty()) {
                        // Fallback: use the first bone that has no parent in the skin list
                        for (int bi = 0; bi < (int)m_skinData.bones.size(); ++bi) {
                            fbxsdk::FbxNode* node = m_skinData.bones[bi].node;
                            if (!node) continue;
                            fbxsdk::FbxNode* parent = node->GetParent();
                            bool parentInSkin = false;
                            if (parent) {
                                std::string parentName = parent->GetName();
                                if (m_skinData.boneNameToIndex.count(parentName) > 0) {
                                    parentInSkin = true;
                                }
                            }
                            if (!parentInSkin) {
                                m_rootBoneIndex = bi;
                                fbxsdk::FbxVector4 bindPos = s_bindWorldMatrices[bi].GetT();
                                m_rootBoneBindX = (float)bindPos[0];
                                m_rootBoneBindY = (float)bindPos[1];
                                m_rootBoneBindZ = (float)bindPos[2];
                                Logger::Instance().Info("PreviewRenderer: Root bone (fallback): " + m_skinData.bones[bi].name);
                                break;
                            }
                        }
                    }
                }
            }

            struct MatGroup {
                std::vector<float> vertices;
                std::vector<unsigned int> indices;
                int materialIndex = 0;
            };
            std::vector<MatGroup> groups(numGroups);
            for (int g = 0; g < numGroups; ++g) {
                groups[g].materialIndex = g;
            }

            for (int p = 0; p < polyCount; ++p) {
                int g = polyMaterialIdx[p];
                unsigned int baseIdx = (unsigned int)(groups[g].vertices.size() / 9);
                for (int v = 0; v < 3; ++v) {
                    int cpIdx = mesh->GetPolygonVertex(p, v);
                    fbxsdk::FbxVector4 pos = mesh->GetControlPointAt(cpIdx);
                    fbxsdk::FbxVector4 normal(0, 1, 0, 0);
                    fbxsdk::FbxVector2 uv(0, 0);

                    if (normalElement) {
                        switch (normalElement->GetMappingMode()) {
                        case fbxsdk::FbxLayerElement::eByPolygonVertex:
                            {
                                int normalIdx = p * 3 + v;
                                if (normalElement->GetReferenceMode() == fbxsdk::FbxLayerElement::eDirect)
                                    normal = normalElement->GetDirectArray().GetAt(normalIdx);
                                else if (normalElement->GetReferenceMode() == fbxsdk::FbxLayerElement::eIndexToDirect) {
                                    int id = normalElement->GetIndexArray().GetAt(normalIdx);
                                    normal = normalElement->GetDirectArray().GetAt(id);
                                }
                            }
                            break;
                        case fbxsdk::FbxLayerElement::eByControlPoint:
                            if (normalElement->GetReferenceMode() == fbxsdk::FbxLayerElement::eDirect) {
                                if (cpIdx >= 0 && cpIdx < normalElement->GetDirectArray().GetCount()) {
                                    normal = normalElement->GetDirectArray().GetAt(cpIdx);
                                }
                            } else if (normalElement->GetReferenceMode() == fbxsdk::FbxLayerElement::eIndexToDirect) {
                                if (cpIdx >= 0 && cpIdx < normalElement->GetIndexArray().GetCount()) {
                                    int id = normalElement->GetIndexArray().GetAt(cpIdx);
                                    if (id >= 0 && id < normalElement->GetDirectArray().GetCount()) {
                                        normal = normalElement->GetDirectArray().GetAt(id);
                                    }
                                }
                            }
                            break;
                        default:
                            break;
                        }
                    }

                    if (uvElement) {
                        switch (uvElement->GetMappingMode()) {
                        case fbxsdk::FbxLayerElement::eByPolygonVertex:
                            {
                                int uvIdx = mesh->GetTextureUVIndex(p, v);
                                if (uvIdx >= 0 && uvIdx < uvElement->GetDirectArray().GetCount()) {
                                    uv = uvElement->GetDirectArray().GetAt(uvIdx);
                                }
                            }
                            break;
                        case fbxsdk::FbxLayerElement::eByControlPoint:
                            if (uvElement->GetReferenceMode() == fbxsdk::FbxLayerElement::eDirect) {
                                if (cpIdx >= 0 && cpIdx < uvElement->GetDirectArray().GetCount()) {
                                    uv = uvElement->GetDirectArray().GetAt(cpIdx);
                                }
                            } else if (uvElement->GetReferenceMode() == fbxsdk::FbxLayerElement::eIndexToDirect) {
                                if (cpIdx >= 0 && cpIdx < uvElement->GetIndexArray().GetCount()) {
                                    int id = uvElement->GetIndexArray().GetAt(cpIdx);
                                    if (id >= 0 && id < uvElement->GetDirectArray().GetCount()) {
                                        uv = uvElement->GetDirectArray().GetAt(id);
                                    }
                                }
                            }
                            break;
                        default:
                            break;
                        }
                    }

                    float vx = (float)pos[0], vy = (float)pos[1], vz = (float)pos[2];
                    float nx = (float)normal[0], ny = (float)normal[1], nz = (float)normal[2];
                    float u = (float)uv[0], v2 = 1.0f - (float)uv[1];

                    groups[g].vertices.push_back(vx);
                    groups[g].vertices.push_back(vy);
                    groups[g].vertices.push_back(vz);
                    groups[g].vertices.push_back(nx);
                    groups[g].vertices.push_back(ny);
                    groups[g].vertices.push_back(nz);
                    groups[g].vertices.push_back(u);
                    groups[g].vertices.push_back(v2);
                    groups[g].vertices.push_back((float)cpIdx);

                    m_minX = std::min(m_minX, vx); m_maxX = std::max(m_maxX, vx);
                    m_minY = std::min(m_minY, vy); m_maxY = std::max(m_maxY, vy);
                    m_minZ = std::min(m_minZ, vz); m_maxZ = std::max(m_maxZ, vz);
                }
                groups[g].indices.push_back(baseIdx);
                groups[g].indices.push_back(baseIdx + 1);
                groups[g].indices.push_back(baseIdx + 2);
            }

            for (int g = 0; g < numGroups; ++g) {
                if (groups[g].vertices.empty()) continue;

                SubMesh sm;
                sm.hasTexture = false;
                sm.diffuseColor[0] = 0.7f; sm.diffuseColor[1] = 0.55f; sm.diffuseColor[2] = 0.45f;

                if (groups[g].materialIndex < materialCount) {
                    auto* mat = node->GetMaterial(groups[g].materialIndex);
                    GetMaterialColor(mat, &sm.diffuseColor[0], &sm.diffuseColor[1], &sm.diffuseColor[2]);
                    sm.textureObj = LoadMaterialTexture(mat, fbxDir);
                    if (sm.textureObj) sm.hasTexture = true;
                }

                int vCount = (int)groups[g].vertices.size() / 9;
                sm.verticesCPU.resize(vCount * kFloatsPerVertex);
                sm.cpIndices.resize(vCount);
                for (int i = 0; i < vCount; ++i) {
                    sm.verticesCPU[i * kFloatsPerVertex + 0] = groups[g].vertices[i * 9 + 0];
                    sm.verticesCPU[i * kFloatsPerVertex + 1] = groups[g].vertices[i * 9 + 1];
                    sm.verticesCPU[i * kFloatsPerVertex + 2] = groups[g].vertices[i * 9 + 2];
                    sm.verticesCPU[i * kFloatsPerVertex + 3] = groups[g].vertices[i * 9 + 3];
                    sm.verticesCPU[i * kFloatsPerVertex + 4] = groups[g].vertices[i * 9 + 4];
                    sm.verticesCPU[i * kFloatsPerVertex + 5] = groups[g].vertices[i * 9 + 5];
                    sm.verticesCPU[i * kFloatsPerVertex + 6] = groups[g].vertices[i * 9 + 6];
                    sm.verticesCPU[i * kFloatsPerVertex + 7] = groups[g].vertices[i * 9 + 7];
                    sm.cpIndices[i] = (int)groups[g].vertices[i * 9 + 8];
                }
                sm.indicesCPU = groups[g].indices;

                {
                    float cx = (m_minX + m_maxX) * 0.5f;
                    float cy = (m_minY + m_maxY) * 0.5f;
                    float cz = (m_minZ + m_maxZ) * 0.5f;
                    int triCount = (int)sm.indicesCPU.size() / 3;
                    for (int t = 0; t < triCount; ++t) {
                        int i0 = sm.indicesCPU[t * 3];
                        int i1 = sm.indicesCPU[t * 3 + 1];
                        int i2 = sm.indicesCPU[t * 3 + 2];

                        float p0x = sm.verticesCPU[i0 * kFloatsPerVertex + 0];
                        float p0y = sm.verticesCPU[i0 * kFloatsPerVertex + 1];
                        float p0z = sm.verticesCPU[i0 * kFloatsPerVertex + 2];
                        float p1x = sm.verticesCPU[i1 * kFloatsPerVertex + 0];
                        float p1y = sm.verticesCPU[i1 * kFloatsPerVertex + 1];
                        float p1z = sm.verticesCPU[i1 * kFloatsPerVertex + 2];
                        float p2x = sm.verticesCPU[i2 * kFloatsPerVertex + 0];
                        float p2y = sm.verticesCPU[i2 * kFloatsPerVertex + 1];
                        float p2z = sm.verticesCPU[i2 * kFloatsPerVertex + 2];

                        float e1x = p1x - p0x, e1y = p1y - p0y, e1z = p1z - p0z;
                        float e2x = p2x - p0x, e2y = p2y - p0y, e2z = p2z - p0z;
                        float fnx = e1y * e2z - e1z * e2y;
                        float fny = e1z * e2x - e1x * e2z;
                        float fnz = e1x * e2y - e1y * e2x;
                        float fnlen = sqrtf(fnx*fnx + fny*fny + fnz*fnz);
                        if (fnlen < 1e-8f) continue;
                        fnx /= fnlen; fny /= fnlen; fnz /= fnlen;

                        float tcx = (p0x + p1x + p2x) / 3.0f - cx;
                        float tcy = (p0y + p1y + p2y) / 3.0f - cy;
                        float tcz = (p0z + p1z + p2z) / 3.0f - cz;
                        if (fnx * tcx + fny * tcy + fnz * tcz < 0.0f) {
                            fnx = -fnx; fny = -fny; fnz = -fnz;
                        }

                        int verts[3] = {i0, i1, i2};
                        for (int vi = 0; vi < 3; ++vi) {
                            int idx = verts[vi];
                            float nx = sm.verticesCPU[idx * kFloatsPerVertex + 3];
                            float ny = sm.verticesCPU[idx * kFloatsPerVertex + 4];
                            float nz = sm.verticesCPU[idx * kFloatsPerVertex + 5];
                            if (nx * fnx + ny * fny + nz * fnz < 0.0f) {
                                sm.verticesCPU[idx * kFloatsPerVertex + 3] = -nx;
                                sm.verticesCPU[idx * kFloatsPerVertex + 4] = -ny;
                                sm.verticesCPU[idx * kFloatsPerVertex + 5] = -nz;
                            }
                        }
                    }
                }

                glad_glGenVertexArrays(1, &sm.vao);
                glad_glGenBuffers(1, &sm.vbo);
                glad_glGenBuffers(1, &sm.ebo);

                glad_glBindVertexArray(sm.vao);

                glad_glBindBuffer(GL_ARRAY_BUFFER, sm.vbo);
                glad_glBufferData(GL_ARRAY_BUFFER,
                    sm.verticesCPU.size() * sizeof(float),
                    sm.verticesCPU.data(), GL_DYNAMIC_DRAW);

                glad_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sm.ebo);
                glad_glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                    sm.indicesCPU.size() * sizeof(unsigned int),
                    sm.indicesCPU.data(), GL_STATIC_DRAW);

                glad_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kFloatsPerVertex * sizeof(float), (void*)0);
                glad_glEnableVertexAttribArray(0);

                glad_glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, kFloatsPerVertex * sizeof(float), (void*)(3 * sizeof(float)));
                glad_glEnableVertexAttribArray(1);

                glad_glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, kFloatsPerVertex * sizeof(float), (void*)(6 * sizeof(float)));
                glad_glEnableVertexAttribArray(2);

                glad_glBindVertexArray(0);

                sm.indexCount = (int)sm.indicesCPU.size();
                totalVertices += vCount;
                totalTriangles += (int)sm.indicesCPU.size() / 3;

                m_subMeshes.push_back(std::move(sm));
            }

            meshIndex++;
        }
        for (int i = 0; i < node->GetChildCount(); ++i) {
            processNode(node->GetChild(i));
        }
    };

    processNode(m_fbxScene->GetRootNode());

    if (m_subMeshes.empty()) {
        m_fbxScene->Destroy(); m_fbxScene = nullptr;
        m_fbxManager->Destroy(); m_fbxManager = nullptr;
        return false;
    }

    m_meshLoaded = true;

    m_origMinX = m_minX; m_origMaxX = m_maxX;
    m_origMinY = m_minY; m_origMaxY = m_maxY;
    m_origMinZ = m_minZ; m_origMaxZ = m_maxZ;

    m_animBBoxComputed = false;

    for (auto& sm : m_subMeshes) {
        sm.verticesOriginal = sm.verticesCPU;
    }

    if (m_hasAnimation) {
        ComputeAnimationBBox();
        // Apply skinning at animation time 0 so the character is shown
        // in animated pose (not bind pose) from the start. Bind pose may
        // face a different direction than the animated pose.
        m_animNeedsSkinUpdate = true;
        Logger::Instance().Info("PreviewRenderer: Applying initial skin at anim time 0");
    }

    float rangeX = m_maxX - m_minX;
    float rangeY = m_maxY - m_minY;
    float rangeZ = m_maxZ - m_minZ;
    float maxRange = rangeX;
    if (rangeY > maxRange) maxRange = rangeY;
    if (rangeZ > maxRange) maxRange = rangeZ;

    int texCount = 0;
    for (const auto& sm : m_subMeshes) {
        if (sm.hasTexture) texCount++;
    }

    Logger::Instance().Info("PreviewRenderer: Loaded " + std::to_string(totalVertices) +
                 " vertices, " + std::to_string(totalTriangles) + " triangles, " +
                 std::to_string(m_subMeshes.size()) + " sub-meshes, " +
                 std::to_string(texCount) + " textures" +
                 (m_hasAnimation ? ", animation: " + std::to_string(m_animDuration) + "s" : "") +
                 ", " + std::to_string(m_skinData.bones.size()) + " bones");
    Logger::Instance().Info("PreviewRenderer: BBox ["
                 + std::to_string(m_minX) + "," + std::to_string(m_minY) + "," + std::to_string(m_minZ)
                 + "] to [" + std::to_string(m_maxX) + "," + std::to_string(m_maxY) + "," + std::to_string(m_maxZ)
                 + "] maxRange=" + std::to_string(maxRange));
    return true;
}
