#pragma once

#include "AnimationData.h"

struct ProjectionAxes {
    float rightX, rightY, rightZ;
    float upX, upY, upZ;
    float viewX, viewY, viewZ;
    // Perspective parameters (perspective=false -> pure orthographic)
    bool perspective = false;
    float camDist = 0.0f;     // camera distance from model center along -view
    float centerX = 0.0f;     // model center on the screen plane (unrotated
    float centerY = 0.0f;     // basis): perspective scales around this point
    float centerDepth = 0.0f; // model center depth: plane with scale == 1
};

inline void ProjectWorldPos(float wx, float wy, float wz,
                            const ProjectionAxes& axes, float scale,
                            float& outX, float& outY, float& outDepth) {
    float x = wx * axes.rightX + wy * axes.rightY + wz * axes.rightZ;
    float y = wx * axes.upX + wy * axes.upY + wz * axes.upZ;
    float depth = wx * axes.viewX + wy * axes.viewY + wz * axes.viewZ;
    if (axes.perspective && axes.camDist > 0.0f) {
        // Pinhole camera on the view axis through the model center:
        // scale around (centerX, centerY) by camDist/(camDist+depth-centerDepth).
        // Points at the model center keep orthographic size; nearer points
        // (depth < centerDepth) are magnified, farther ones shrunk.
        float z = axes.camDist + (depth - axes.centerDepth);
        if (z < axes.camDist * 0.05f) z = axes.camDist * 0.05f; // near clamp
        float persp = axes.camDist / z;
        outX = ((x - axes.centerX) * persp + axes.centerX) * scale;
        outY = ((y - axes.centerY) * persp + axes.centerY) * scale;
    } else {
        outX = x * scale;
        outY = y * scale;
    }
    outDepth = depth; // linear depth, used for sorting
}

class Projector {
public:
    static ProjectionAxes ComputeProjectionAxes(const ProjectionConfig& config);
    Skeleton2DData Project(const Skeleton3DData& skeleton3D, const ProjectionConfig& config);

private:
    Transform2D ProjectLocalTransform(const Transform3D& local, const ProjectionConfig& config);
};
