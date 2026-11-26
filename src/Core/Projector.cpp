#include "Projector.h"
#include "MathUtils.h"
#include "Logger.h"
#include <cmath>
#include <unordered_map>

struct Bone2DWorld {
    float worldX = 0.0f, worldY = 0.0f;
    float worldRot = 0.0f;
};

ProjectionAxes Projector::ComputeProjectionAxes(const ProjectionConfig& config) {
    ProjectionAxes axes;

    if (config.mode == ProjectionMode::FrontView) {
        axes = { 0,0,-1, 0,1,0, 1,0,0 };
    } else if (config.mode == ProjectionMode::SideView) {
        axes = { 1,0,0, 0,1,0, 0,0,1 };
    } else {
        float vx = config.viewDirX, vy = config.viewDirY, vz = config.viewDirZ;
        float ux = config.upDirX, uy = config.upDirY, uz = config.upDirZ;

        float vlen = sqrtf(vx*vx + vy*vy + vz*vz);
        if (vlen > 0.0001f) { vx/=vlen; vy/=vlen; vz/=vlen; }
        else { vx=1; vy=0; vz=0; }

        float rx = uy*vz - uz*vy;
        float ry = uz*vx - ux*vz;
        float rz = ux*vy - uy*vx;
        float rlen = sqrtf(rx*rx + ry*ry + rz*rz);
        if (rlen > 0.0001f) { rx/=rlen; ry/=rlen; rz/=rlen; }
        else { rx=0; ry=0; rz=-1; }

        float sx = vy*rz - vz*ry;
        float sy = vz*rx - vx*rz;
        float sz = vx*ry - vy*rx;

        axes = { rx,ry,rz, sx,sy,sz, vx,vy,vz };
    }

    if (config.flipX) { axes.rightX = -axes.rightX; axes.rightY = -axes.rightY; axes.rightZ = -axes.rightZ; }
    if (config.flipY) { axes.upX = -axes.upX; axes.upY = -axes.upY; axes.upZ = -axes.upZ; }

    axes.perspective = config.perspective;
    axes.camDist = config.cameraDistance;
    axes.centerX = config.projCenterX;
    axes.centerY = config.projCenterY;
    axes.centerDepth = config.projCenterDepth;

    return axes;
}

static void ComputeWorldRotationsPositionBased(const Skeleton3DData& skeleton3D,
                                  const std::unordered_map<std::string, int>& boneNameToIdx,
                                  const std::unordered_map<std::string, std::vector<std::string>>& childrenMap,
                                  std::vector<Bone2DWorld>& worldData) {
    int boneCount = static_cast<int>(skeleton3D.bones.size());
    for (int i = 0; i < boneCount; ++i) {
        const auto& bone = skeleton3D.bones[i];
        auto it = childrenMap.find(bone.name);
        if (it != childrenMap.end() && !it->second.empty()) {
            int primaryChildIdx = -1;
            for (const auto& childName : it->second) {
                auto cit = boneNameToIdx.find(childName);
                if (cit != boneNameToIdx.end()) {
                    primaryChildIdx = cit->second;
                    break;
                }
            }
            if (primaryChildIdx >= 0) {
                float dx = worldData[primaryChildIdx].worldX - worldData[i].worldX;
                float dy = worldData[primaryChildIdx].worldY - worldData[i].worldY;
                float len = sqrtf(dx * dx + dy * dy);
                if (len > 0.001f) {
                    worldData[i].worldRot = atan2f(dy, dx) * 180.0f / 3.14159265f;
                } else {
                    if (!bone.parentName.empty()) {
                        auto pit = boneNameToIdx.find(bone.parentName);
                        if (pit != boneNameToIdx.end()) {
                            worldData[i].worldRot = worldData[pit->second].worldRot;
                        }
                    }
                }
            }
        } else {
            if (!bone.parentName.empty()) {
                auto pit = boneNameToIdx.find(bone.parentName);
                if (pit != boneNameToIdx.end()) {
                    float dx = worldData[i].worldX - worldData[pit->second].worldX;
                    float dy = worldData[i].worldY - worldData[pit->second].worldY;
                    float len = sqrtf(dx * dx + dy * dy);
                    if (len > 0.001f) {
                        worldData[i].worldRot = atan2f(dy, dx) * 180.0f / 3.14159265f;
                    } else {
                        worldData[i].worldRot = worldData[pit->second].worldRot;
                    }
                }
            }
        }
    }
}

static void ApplyFlip(const ProjectionConfig& config, std::vector<Bone2DWorld>& worldData) {
    for (auto& bw : worldData) {
        if (config.flipX) bw.worldX = -bw.worldX;
        if (config.flipY) bw.worldY = -bw.worldY;
        if (config.flipX != config.flipY) bw.worldRot = -bw.worldRot;
    }
}

static void ComputeLocalFromWorld(const std::vector<Bone2DWorld>& worldData,
                                  const Skeleton3DData& skeleton3D,
                                  const std::unordered_map<std::string, int>& boneNameToIdx,
                                  float& outX, float& outY, float& outRot, int boneIdx) {
    const auto& bone = skeleton3D.bones[boneIdx];
    if (bone.parentName.empty()) {
        outX = worldData[boneIdx].worldX;
        outY = worldData[boneIdx].worldY;
        outRot = worldData[boneIdx].worldRot;
    } else {
        auto pit = boneNameToIdx.find(bone.parentName);
        int parentIdx = (pit != boneNameToIdx.end()) ? pit->second : -1;
        if (parentIdx >= 0) {
            float dx = worldData[boneIdx].worldX - worldData[parentIdx].worldX;
            float dy = worldData[boneIdx].worldY - worldData[parentIdx].worldY;
            float negParentRot = -worldData[parentIdx].worldRot * 3.14159265f / 180.0f;
            float cosR = cosf(negParentRot);
            float sinR = sinf(negParentRot);
            outX = cosR * dx - sinR * dy;
            outY = sinR * dx + cosR * dy;
            outRot = worldData[boneIdx].worldRot - worldData[parentIdx].worldRot;
        } else {
            outX = worldData[boneIdx].worldX;
            outY = worldData[boneIdx].worldY;
            outRot = worldData[boneIdx].worldRot;
        }
    }
}

Skeleton2DData Projector::Project(const Skeleton3DData& skeleton3D, const ProjectionConfig& config) {
    Skeleton2DData result;
    result.name = skeleton3D.name;
    result.duration = skeleton3D.duration;
    result.startTime = skeleton3D.startTime;

    int boneCount = static_cast<int>(skeleton3D.bones.size());
    if (boneCount == 0) return result;

    ProjectionAxes axes = ComputeProjectionAxes(config);
    float scale = config.scaleFactor;

    Logger::Instance().Info("Projector: PURE POSITION-BASED (original method)");

    std::unordered_map<std::string, int> boneNameToIdx;
    for (int i = 0; i < boneCount; ++i) {
        boneNameToIdx[skeleton3D.bones[i].name] = i;
    }

    std::unordered_map<std::string, std::vector<std::string>> childrenMap;
    for (const auto& bone : skeleton3D.bones) {
        if (!bone.parentName.empty()) {
            childrenMap[bone.parentName].push_back(bone.name);
        }
    }

    int numAnimFrames = 0;
    for (const auto& bone : skeleton3D.bones) {
        if (!bone.tracks.empty() && !bone.tracks[0].keyframes.empty()) {
            numAnimFrames = static_cast<int>(bone.tracks[0].keyframes.size());
            break;
        }
    }

    // Setup pose
    std::vector<Bone2DWorld> setupWorld(boneCount);
    for (int i = 0; i < boneCount; ++i) {
        const auto& bone = skeleton3D.bones[i];
        float depth;
        ProjectWorldPos(bone.globalTransform.tx, bone.globalTransform.ty,
                        bone.globalTransform.tz, axes, scale,
                        setupWorld[i].worldX, setupWorld[i].worldY, depth);
    }
    ComputeWorldRotationsPositionBased(skeleton3D, boneNameToIdx, childrenMap, setupWorld);
    ApplyFlip(config, setupWorld);

    // Animation keyframes
    std::vector<std::vector<Bone2DWorld>> animWorld(numAnimFrames,
        std::vector<Bone2DWorld>(boneCount));

    for (int kf = 0; kf < numAnimFrames; ++kf) {
        for (int i = 0; i < boneCount; ++i) {
            const auto& bone = skeleton3D.bones[i];
            if (!bone.tracks.empty() && kf < static_cast<int>(bone.tracks[0].keyframes.size())) {
                const auto& kf3 = bone.tracks[0].keyframes[kf];
                float depth;
                ProjectWorldPos(kf3.worldTx, kf3.worldTy, kf3.worldTz,
                                axes, scale,
                                animWorld[kf][i].worldX, animWorld[kf][i].worldY, depth);
            } else {
                animWorld[kf][i].worldX = setupWorld[i].worldX;
                animWorld[kf][i].worldY = setupWorld[i].worldY;
            }
        }
        ComputeWorldRotationsPositionBased(skeleton3D, boneNameToIdx, childrenMap, animWorld[kf]);
        ApplyFlip(config, animWorld[kf]);
    }

    // Build output tracks
    for (int i = 0; i < boneCount; ++i) {
        const auto& bone = skeleton3D.bones[i];
        Bone2DTrack track;
        track.boneName = bone.name;
        track.parentName = bone.parentName;

        float localX, localY, localRot;
        ComputeLocalFromWorld(setupWorld, skeleton3D, boneNameToIdx,
                              localX, localY, localRot, i);

        Bone2DKeyframe setupKf;
        setupKf.time = 0.0f;
        setupKf.transform.x = localX;
        setupKf.transform.y = localY;
        setupKf.transform.rotation = MathUtils::NormalizeAngle(localRot);
        setupKf.transform.scaleX = 1.0f;
        setupKf.transform.scaleY = 1.0f;
        track.keyframes.push_back(setupKf);

        for (int kf = 0; kf < numAnimFrames; ++kf) {
            float kfLocalX, kfLocalY, kfLocalRot;
            ComputeLocalFromWorld(animWorld[kf], skeleton3D, boneNameToIdx,
                                  kfLocalX, kfLocalY, kfLocalRot, i);

            float kfTime = 0.0f;
            if (!bone.tracks.empty() && kf < static_cast<int>(bone.tracks[0].keyframes.size())) {
                kfTime = bone.tracks[0].keyframes[kf].time;
            }

            Bone2DKeyframe kf2;
            kf2.time = kfTime;
            kf2.transform.x = kfLocalX;
            kf2.transform.y = kfLocalY;
            kf2.transform.rotation = MathUtils::NormalizeAngle(kfLocalRot);
            kf2.transform.scaleX = 1.0f;
            kf2.transform.scaleY = 1.0f;
            track.keyframes.push_back(kf2);
        }

        result.tracks.push_back(track);
    }

    Logger::Instance().Info("Projected " + std::to_string(result.tracks.size()) + " bones to 2D (position-based)");
    return result;
}

Transform2D Projector::ProjectLocalTransform(const Transform3D& local, const ProjectionConfig& config) {
    Transform2D result;

    float rxRad = local.rx * 3.14159265f / 180.0f;
    float ryRad = local.ry * 3.14159265f / 180.0f;
    float rzRad = local.rz * 3.14159265f / 180.0f;

    float cx = cosf(rxRad), sx = sinf(rxRad);
    float cy = cosf(ryRad), sy = sinf(ryRad);
    float cz = cosf(rzRad), sz = sinf(rzRad);

    float m00 = cy * cz + sx * sy * sz;
    float m01 = -cy * sz + sx * sy * cz;
    float m10 = cx * sz;
    float m11 = cx * cz;
    float m20 = -sy * cz + sx * cy * sz;
    float m21 = sy * sz + sx * cy * cz;

    float projX, projY, rot2D;
    float a2d, b2d, c2d, d2d;

    if (config.mode == ProjectionMode::FrontView) {
        projX = local.tx;
        projY = local.ty;
        a2d = m00; b2d = m01;
        c2d = m10; d2d = m11;
    } else if (config.mode == ProjectionMode::SideView) {
        projX = local.tz;
        projY = local.ty;
        a2d = m20; b2d = m21;
        c2d = m10; d2d = m11;
    } else {
        float vx = config.viewDirX, vy = config.viewDirY, vz = config.viewDirZ;
        float len = sqrtf(vx*vx + vy*vy + vz*vz);
        if (len > 1e-6f) { vx /= len; vy /= len; vz /= len; }

        projX = local.tx * vx + local.tz * vz;
        projY = local.ty;

        a2d = m00 * vx + m20 * vz;
        b2d = m01 * vx + m21 * vz;
        c2d = m10;
        d2d = m11;
    }

    float det = a2d * d2d - b2d * c2d;
    if (det < 0) {
        a2d = -a2d; b2d = -b2d;
        c2d = -c2d; d2d = -d2d;
    }

    rot2D = atan2f(c2d, a2d) * 180.0f / 3.14159265f;

    result.x = projX * config.scaleFactor;
    result.y = projY * config.scaleFactor;
    result.rotation = rot2D;

    if (config.mode == ProjectionMode::FrontView) {
        result.scaleX = local.sx;
        result.scaleY = local.sy;
    } else if (config.mode == ProjectionMode::SideView) {
        result.scaleX = local.sz;
        result.scaleY = local.sy;
    } else {
        float vx = config.viewDirX, vz = config.viewDirZ;
        float len = sqrtf(vx*vx + vz*vz);
        if (len > 1e-6f) { vx /= len; vz /= len; }
        result.scaleX = (local.sx * fabsf(vx) + local.sz * fabsf(vz));
        result.scaleY = local.sy;
    }

    if (config.flipX) result.x = -result.x;
    if (config.flipY) result.y = -result.y;
    if (config.flipX != config.flipY) result.rotation = -result.rotation;

    result.rotation = MathUtils::NormalizeAngle(result.rotation);

    return result;
}
