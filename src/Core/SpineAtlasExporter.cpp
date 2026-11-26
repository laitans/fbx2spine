#include "SpineAtlasExporter.h"
#include "Logger.h"
#include "ErrorCode.h"
#include "FBXLoader.h"
#include "UnicodePath.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <fbxsdk.h>
#include <fstream>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <algorithm>
#include <unordered_map>
#include <functional>
#include <limits>
#include <cctype>

#ifdef _WIN32
#include <windows.h>
#include <codecvt>
#include <locale>
#endif

namespace fs = std::filesystem;

// Map a bone name to a body part name for mesh splitting.
// Mixamo-style humanoid skeleton: head, torso, arm_L/R, leg_L/R.
// Handles both raw names ("Head") and Mixamo namespaced names ("mixamorig:Head").
static std::string GetPartNameFromBoneName(const std::string& boneName) {
    // Strip Mixamo "mixamorig:" namespace prefix so the rest of the
    // matching logic works on the bare bone name.
    std::string name = boneName;
    const std::string mixamoPrefix = "mixamorig:";
    if (name.rfind(mixamoPrefix, 0) == 0) {
        name = name.substr(mixamoPrefix.size());
    }

    if (name == "Head" || name == "HeadTop_End" || name == "Neck") return "head";
    if (name == "Hips" || name == "Spine" || name == "Spine1" || name == "Spine2") return "torso";
    if (name.find("LeftShoulder") == 0 || name.find("LeftArm") == 0 ||
        name.find("LeftForeArm") == 0 || name.find("LeftHand") == 0) return "arm_L";
    if (name.find("RightShoulder") == 0 || name.find("RightArm") == 0 ||
        name.find("RightForeArm") == 0 || name.find("RightHand") == 0) return "arm_R";
    if (name.find("LeftUpLeg") == 0 || name.find("LeftLeg") == 0 ||
        name.find("LeftFoot") == 0 || name.find("LeftToe") == 0) return "leg_L";
    if (name.find("RightUpLeg") == 0 || name.find("RightLeg") == 0 ||
        name.find("RightFoot") == 0 || name.find("RightToe") == 0) return "leg_R";
    return "torso";  // default
}

// Split a body-part mesh into independent 3D connected components.
// Each component becomes its own MeshData so it can have its own slot,
// allowing the Spine runtime to reorder components per-frame via draw order
// animation. This fixes color-block artifacts caused by a fixed triangle
// order inside a single mesh attachment when components swap depth (e.g. head
// rotation swaps the front/back order of hair vs face vs tie).
//
// Connectivity is based on shared control point indices (cpIdx): two triangles
// that share at least one control point belong to the same component. This
// separates independent geometric parts (face / hair / tie) inside a body part.
//
// After initial grouping, small components (< smallCompTriThreshold triangles)
// are merged into the nearest large component by 2D centroid distance. This
// avoids creating dozens of tiny slots for stray triangles (e.g. buttons,
// eyelashes) while keeping the major parts (face, hair, tie) as independent slots.
static std::vector<MeshData> SplitMeshBy3DConnectivity(const MeshData& src,
                                                       const ProjectionAxes& axes) {
    std::vector<MeshData> result;
    if (src.triangles.empty()) return result;

    const size_t triCount = src.triangles.size() / 3;

    // Compute 2D projected position for each vertex (used for centroid distance).
    struct Pos2D { float x; float y; };
    std::vector<Pos2D> vertPos2D(src.vertices.size(), {0.0f, 0.0f});
    if (!src.animatedPositions.empty()) {
        const auto& frame0 = src.animatedPositions[0];
        for (size_t vi = 0; vi < src.vertices.size() && vi * 3 + 2 < frame0.positions.size(); ++vi) {
            float wx = frame0.positions[vi * 3];
            float wy = frame0.positions[vi * 3 + 1];
            float wz = frame0.positions[vi * 3 + 2];
            vertPos2D[vi].x = wx * axes.rightX + wy * axes.rightY + wz * axes.rightZ;
            vertPos2D[vi].y = wx * axes.upX    + wy * axes.upY    + wz * axes.upZ;
        }
    } else {
        for (size_t vi = 0; vi < src.vertices.size(); ++vi) {
            vertPos2D[vi].x = src.vertices[vi].x;
            vertPos2D[vi].y = src.vertices[vi].y;
        }
    }

    // Union-Find on cpIdx: triangles sharing a cpIdx belong to the same component.
    std::unordered_map<int, int> cpParent;
    std::function<int(int)> find = [&](int x) {
        auto it = cpParent.find(x);
        if (it == cpParent.end()) {
            cpParent[x] = x;
            return x;
        }
        if (it->second != x) {
            it->second = find(it->second);
        }
        return it->second;
    };
    auto unite = [&](int a, int b) {
        if (a < 0 || b < 0) return;
        int ra = find(a), rb = find(b);
        if (ra != rb) cpParent[ra] = rb;
    };

    // Unite control points within each triangle
    for (size_t ti = 0; ti < triCount; ++ti) {
        unsigned short i0 = src.triangles[ti * 3];
        unsigned short i1 = src.triangles[ti * 3 + 1];
        unsigned short i2 = src.triangles[ti * 3 + 2];
        int cp0 = src.vertices[i0].cpIdx;
        int cp1 = src.vertices[i1].cpIdx;
        int cp2 = src.vertices[i2].cpIdx;
        unite(cp0, cp1);
        unite(cp0, cp2);
        unite(cp1, cp2);
    }

    // Group triangles by their root cpIdx
    std::unordered_map<int, std::vector<size_t>> rootToTris;
    for (size_t ti = 0; ti < triCount; ++ti) {
        unsigned short i0 = src.triangles[ti * 3];
        unsigned short i1 = src.triangles[ti * 3 + 1];
        unsigned short i2 = src.triangles[ti * 3 + 2];
        int root = -1;
        int cps[3] = { src.vertices[i0].cpIdx, src.vertices[i1].cpIdx, src.vertices[i2].cpIdx };
        for (int k = 0; k < 3; ++k) {
            if (cps[k] >= 0) { root = find(cps[k]); break; }
        }
        rootToTris[root].push_back(ti);
    }

    // Collect components and compute their 2D centroid + size
    struct ComponentInfo {
        int root;
        std::vector<size_t> triIndices;
        float centroidX;
        float centroidY;
        size_t triCount;
    };
    std::vector<ComponentInfo> comps;
    comps.reserve(rootToTris.size());
    for (const auto& kv : rootToTris) {
        ComponentInfo ci;
        ci.root = kv.first;
        ci.triIndices = kv.second;
        ci.triCount = kv.second.size();
        double sx = 0.0, sy = 0.0;
        size_t vcount = 0;
        for (size_t ti : kv.second) {
            for (int vi = 0; vi < 3; ++vi) {
                unsigned short vIdx = src.triangles[ti * 3 + vi];
                sx += vertPos2D[vIdx].x;
                sy += vertPos2D[vIdx].y;
                vcount++;
            }
        }
        ci.centroidX = vcount > 0 ? static_cast<float>(sx / vcount) : 0.0f;
        ci.centroidY = vcount > 0 ? static_cast<float>(sy / vcount) : 0.0f;
        comps.push_back(std::move(ci));
    }

    // Merge small components into the nearest large component.
    // A "large" component has >= smallCompTriThreshold triangles.
    // If no large component exists, all components are merged into one
    // (this happens for body parts like legs where the mesh is highly
    // fragmented and no single component dominates).
    const size_t smallCompTriThreshold = 20;
    std::vector<bool> isLarge(comps.size(), false);
    std::vector<int> largeCompIdx;  // index into comps
    for (size_t i = 0; i < comps.size(); ++i) {
        if (comps[i].triCount >= smallCompTriThreshold) {
            isLarge[i] = true;
            largeCompIdx.push_back(static_cast<int>(i));
        }
    }

    // For each small component, find nearest large component by 2D centroid distance
    std::vector<int> mergeTarget(comps.size(), -1);  // index into comps, or -1 if no merge
    if (!largeCompIdx.empty()) {
        for (size_t i = 0; i < comps.size(); ++i) {
            if (isLarge[i]) { mergeTarget[i] = static_cast<int>(i); continue; }
            float bestDist = std::numeric_limits<float>::max();
            int bestLarge = -1;
            for (int li : largeCompIdx) {
                float dx = comps[i].centroidX - comps[li].centroidX;
                float dy = comps[i].centroidY - comps[li].centroidY;
                float d = dx * dx + dy * dy;
                if (d < bestDist) { bestDist = d; bestLarge = li; }
            }
            mergeTarget[i] = bestLarge;
        }
    } else if (comps.size() > 1) {
        // No large component; merge all into the first component to avoid
        // creating dozens of tiny slots.
        for (size_t i = 0; i < comps.size(); ++i) mergeTarget[i] = 0;
    } else {
        for (size_t i = 0; i < comps.size(); ++i) mergeTarget[i] = static_cast<int>(i);
    }

    // Group components by their merge target
    std::unordered_map<int, std::vector<size_t>> targetToCompIndices;
    for (size_t i = 0; i < comps.size(); ++i) {
        targetToCompIndices[mergeTarget[i]].push_back(i);
    }

    // Sort merge targets by total triangle count (descending) for stable naming
    std::vector<std::pair<int, size_t>> targetSizes;
    targetSizes.reserve(targetToCompIndices.size());
    for (const auto& kv : targetToCompIndices) {
        size_t totalTri = 0;
        for (size_t ci : kv.second) totalTri += comps[ci].triCount;
        targetSizes.push_back({ kv.first, totalTri });
    }
    std::sort(targetSizes.begin(), targetSizes.end(),
        [](const std::pair<int, size_t>& a, const std::pair<int, size_t>& b) {
            if (a.second != b.second) return a.second > b.second;
            return a.first < b.first;
        });

    int compIdx = 0;
    for (const auto& ts : targetSizes) {
        const auto& compIndices = targetToCompIndices[ts.first];

        // Collect all triangles for this merged component
        std::vector<size_t> allTriIndices;
        for (size_t ci : compIndices) {
            const auto& tris = comps[ci].triIndices;
            allTriIndices.insert(allTriIndices.end(), tris.begin(), tris.end());
        }

        MeshData subMesh;
        subMesh.name = src.name + "_c" + std::to_string(compIdx);
        subMesh.textureName = src.textureName;
        subMesh.textureWidth = src.textureWidth;
        subMesh.textureHeight = src.textureHeight;
        subMesh.partName = src.partName;
        subMesh.dominantBone = src.dominantBone;

        // Remap vertices
        std::unordered_map<unsigned short, unsigned short> oldToNew;
        std::vector<unsigned short> newToOld;
        for (size_t ti : allTriIndices) {
            for (int vi = 0; vi < 3; ++vi) {
                unsigned short oldIdx = src.triangles[ti * 3 + vi];
                if (oldToNew.find(oldIdx) == oldToNew.end()) {
                    unsigned short newIdx = static_cast<unsigned short>(subMesh.vertices.size());
                    oldToNew[oldIdx] = newIdx;
                    newToOld.push_back(oldIdx);
                    subMesh.vertices.push_back(src.vertices[oldIdx]);
                }
            }
        }
        for (size_t ti : allTriIndices) {
            for (int vi = 0; vi < 3; ++vi) {
                unsigned short oldIdx = src.triangles[ti * 3 + vi];
                subMesh.triangles.push_back(oldToNew[oldIdx]);
            }
        }

        // Split animatedPositions using reverse vertex mapping
        if (!src.animatedPositions.empty()) {
            subMesh.animatedPositions.resize(src.animatedPositions.size());
            for (size_t fi = 0; fi < src.animatedPositions.size(); ++fi) {
                subMesh.animatedPositions[fi].time = src.animatedPositions[fi].time;
                subMesh.animatedPositions[fi].positions.resize(subMesh.vertices.size() * 3);
                for (size_t vi = 0; vi < subMesh.vertices.size(); ++vi) {
                    unsigned short oldIdx = newToOld[vi];
                    subMesh.animatedPositions[fi].positions[vi * 3]     = src.animatedPositions[fi].positions[oldIdx * 3];
                    subMesh.animatedPositions[fi].positions[vi * 3 + 1] = src.animatedPositions[fi].positions[oldIdx * 3 + 1];
                    subMesh.animatedPositions[fi].positions[vi * 3 + 2] = src.animatedPositions[fi].positions[oldIdx * 3 + 2];
                }
            }
        }

        // Recompute avgDepth for this component (depth varies between face/hair/tie)
        if (!subMesh.animatedPositions.empty() && !subMesh.vertices.empty()) {
            double depthSum = 0.0;
            for (const auto& framePos : subMesh.animatedPositions) {
                double frameDepthSum = 0.0;
                for (size_t vi = 0; vi < subMesh.vertices.size(); ++vi) {
                    frameDepthSum += framePos.positions[vi * 3]     * axes.viewX +
                                     framePos.positions[vi * 3 + 1] * axes.viewY +
                                     framePos.positions[vi * 3 + 2] * axes.viewZ;
                }
                depthSum += frameDepthSum / static_cast<double>(subMesh.vertices.size());
            }
            subMesh.avgDepth = static_cast<float>(depthSum / static_cast<double>(subMesh.animatedPositions.size()));
        } else {
            subMesh.avgDepth = src.avgDepth;
        }

        result.push_back(std::move(subMesh));
        compIdx++;
    }
    return result;
}

// Split a mesh into depth-stable segments based on per-frame triangle depth ordering.
//
// Problem: Spine draw order can only reorder slots (mesh attachments), not
// triangles within a mesh. A fixed triangle order (sorted by animation-averaged
// depth) causes color block artifacts when per-frame actual depth differs
// significantly from the average (e.g. head rotation swaps hair/face depth).
//
// Solution: Split the animation into segments where triangle depth ordering is
// relatively stable. Each segment gets its own mesh attachment with triangles
// sorted by that segment's average depth. An attachment timeline switches
// between segments at segment boundaries.
//
// Algorithm:
// 1. Compute per-frame depth of each triangle (3-vertex average)
// 2. For each frame, rank triangles by depth (0=back, N-1=front)
// 3. Use Spearman footrule distance to measure ordering change between frames
// 4. When distance exceeds threshold, start a new segment (up to maxSegments)
// 5. Each segment's triangles are sorted by segment-averaged depth
static std::vector<MeshData> SplitMeshByDepthSegments(const MeshData& src,
                                                       const ProjectionAxes& axes,
                                                       int maxSegments,
                                                       float depthBucket = 0.0f) {
    std::vector<MeshData> result;
    if (src.triangles.empty() || src.vertices.empty() || src.animatedPositions.size() < 2) {
        return result;
    }

    const size_t triCount = src.triangles.size() / 3;
    const size_t frameCount = src.animatedPositions.size();

    if (triCount < 20 || frameCount < 4) {
        return result;  // too small to benefit from segmentation
    }

    // Step 1: Compute per-frame depth AND facing of each triangle.
    //
    // Facing-aware sorting: the mesh winding was unified at export (back-facing
    // triangles were flipped so ALL project with the same 2D winding at t0).
    // The true facing at frame f is the sign of the PERSPECTIVE-PROJECTED 2D
    // winding (computed with the same ProjectWorldPos that generates the deform
    // data, so it matches exactly what the runtime renderer draws), XOR-ed
    // with triFlipped. Back-facing triangles are pushed to the bottom
    // layer (drawn first): on a closed/shell mesh the faces pointing away from
    // the camera are always covered by front-facing ones, so painting them
    // under everything matches 3D occlusion. Average depth alone mis-orders
    // them (a back-facing triangle near the silhouette can have a nearer
    // average depth and wrongly covers front-facing ones -> color blocks).
    //
    // NOTE: facing MUST come from the projected winding, NOT from the 3D
    // normal . view dot product. That dot product is only equivalent to the
    // 2D winding under ORTHOGRAPHIC projection. With the pinhole camera
    // (perspective enabled), off-axis silhouette triangles can have
    // normal . view >= 0 while the camera actually sees their back side (the
    // projected winding flips). Keeping such triangles in the front layer
    // drew back-surface geometry over front parts (shirt back covering the
    // tie around t=8s in Samba Dancing).
    const bool hasFlipInfo = (src.triFlipped.size() == triCount);
    const float kBackfaceLayerOffset = 1.0e6f;  // >> any depth range: full layer separation

    // Winding handedness: (right x up) . view = +1 normally, -1 when exactly
    // one of flipX/flipY is baked into the axes (ComputeProjectionAxes negates
    // right/up), which flips the projected winding convention.
    float rxuX = axes.rightY * axes.upZ - axes.rightZ * axes.upY;
    float rxuY = axes.rightZ * axes.upX - axes.rightX * axes.upZ;
    float rxuZ = axes.rightX * axes.upY - axes.rightY * axes.upX;
    const float handSign =
        (rxuX * axes.viewX + rxuY * axes.viewY + rxuZ * axes.viewZ) >= 0.0f ? 1.0f : -1.0f;
    std::vector<std::vector<float>> triDepths(frameCount, std::vector<float>(triCount, 0.0f));
    std::vector<std::vector<float>> triSortKeys(frameCount, std::vector<float>(triCount, 0.0f));
    // Per-frame facing flag (from projected winding) — kept separate from the
    // sort key so span-boundary checks can use it directly.
    std::vector<std::vector<uint8_t>> triBackFacing(frameCount, std::vector<uint8_t>(triCount, 0));
    // Per-triangle front-direction sign calibrated at frame 0 (see facing test).
    std::vector<float> t0Sign;
    for (size_t f = 0; f < frameCount; ++f) {
        const auto& framePos = src.animatedPositions[f];
        for (size_t t = 0; t < triCount; ++t) {
            unsigned short i0 = src.triangles[t * 3];
            unsigned short i1 = src.triangles[t * 3 + 1];
            unsigned short i2 = src.triangles[t * 3 + 2];
            float x0 = framePos.positions[i0 * 3], y0 = framePos.positions[i0 * 3 + 1], z0 = framePos.positions[i0 * 3 + 2];
            float x1 = framePos.positions[i1 * 3], y1 = framePos.positions[i1 * 3 + 1], z1 = framePos.positions[i1 * 3 + 2];
            float x2 = framePos.positions[i2 * 3], y2 = framePos.positions[i2 * 3 + 1], z2 = framePos.positions[i2 * 3 + 2];
            float d0 = x0 * axes.viewX + y0 * axes.viewY + z0 * axes.viewZ;
            float d1 = x1 * axes.viewX + y1 * axes.viewY + z1 * axes.viewZ;
            float d2 = x2 * axes.viewX + y2 * axes.viewY + z2 * axes.viewZ;
            float triDepth = (d0 + d1 + d2) / 3.0f;
            // Depth bucketing: sub-bucket depth differences are treated as ties,
            // so noise-level order flips between nearly-coplanar triangles stop
            // generating a new unique segment order every frame (JSON size).
            if (depthBucket > 0.0f) {
                triDepth = std::round(triDepth / depthBucket) * depthBucket;
            }
            triDepths[f][t] = triDepth;

            // Facing from the perspective-projected 2D winding of the triangle
            // (same ProjectWorldPos as the deform data => matches the runtime
            // renderer exactly). Uniform scale does not affect the sign, so 1.0.
            float p0x, p0y, p1x, p1y, p2x, p2y, projDepth;
            ProjectWorldPos(x0, y0, z0, axes, 1.0f, p0x, p0y, projDepth);
            ProjectWorldPos(x1, y1, z1, axes, 1.0f, p1x, p1y, projDepth);
            ProjectWorldPos(x2, y2, z2, axes, 1.0f, p2x, p2y, projDepth);
            float crossZ = (p1x - p0x) * (p2y - p0y) - (p2x - p0x) * (p1y - p0y);
            bool flipped = hasFlipInfo && (src.triFlipped[t] != 0);
            bool isFrontNow = flipped ? (handSign * crossZ < 0.0f)
                                      : (handSign * crossZ >= 0.0f);
            // Degenerate (edge-on, near-zero projected area) keeps plain depth ordering.
            bool useLayer = std::fabs(crossZ) > 1e-9f;
            if (useLayer && !isFrontNow) {
                triBackFacing[f][t] = 1;
                triSortKeys[f][t] = triDepths[f][t] - kBackfaceLayerOffset;
            } else {
                triSortKeys[f][t] = triDepths[f][t];
            }
        }
    }

    // Step 1.5: Per-frame z-buffer visibility.
    //
    // Motivation: centroid-depth sorting cannot capture occlusion between
    // overlapping surfaces at the silhouette (e.g. tie / dark-seam triangles
    // of the chest whose centroid is momentarily nearer than the back-shoulder
    // triangles that actually cover them at t=12.24-12.42 in Samba Dancing,
    // painting black blocks over the white shirt). A triangle that is COVERED
    // BY OTHER TRIANGLES OF THE SAME MESH at every pixel is demoted below all
    // visible layers: painting it anywhere in the order then cannot produce
    // wrong pixels, because something else covers it wherever it lands.
    //
    // Method: per frame, rasterize all triangles of this mesh into a small
    // z-buffer (projected with the same ProjectWorldPos as the facing test),
    // keeping the nearest (largest) depth per pixel. A triangle is "invisible"
    // at this frame when none of its covered pixels win. Rasterization is
    // conservative (bounding box expanded by 1px) and tiny triangles are never
    // demoted, so genuinely visible geometry cannot be lost.
    const float kInvisibleLayerOffset = 2.0e6f;  // deeper than the backface layer
    const int kVisGrid = 512;
    const int kVisMinCoverPx = 4;   // below this the triangle is too small to demote
    std::vector<std::vector<uint8_t>> triInvisible(frameCount, std::vector<uint8_t>(triCount, 0));
    std::vector<std::vector<int>> triCoverPx(frameCount, std::vector<int>(triCount, 0));
    {
        const size_t vertCount = src.vertices.size();
        std::vector<float> vpx(vertCount), vpy(vertCount), vpz(vertCount);
        std::vector<float> zbuf(kVisGrid * kVisGrid);
        // Sticky invisibility: a triangle is only flagged invisible when it
        // wins no pixels at BOTH this frame and the previous one. Single-frame
        // z-buffer flicker at silhouette edges would otherwise churn the flag
        // (and with it, layer compatibility for clustering).
        std::vector<uint8_t> prevWin0(triCount, 1);
        for (size_t f = 0; f < frameCount; ++f) {
            const auto& framePos = src.animatedPositions[f];
            // Project all vertices of this frame
            float minX = std::numeric_limits<float>::max(), minY = std::numeric_limits<float>::max();
            float maxX = std::numeric_limits<float>::lowest(), maxY = std::numeric_limits<float>::lowest();
            float minD = std::numeric_limits<float>::max(), maxD = std::numeric_limits<float>::lowest();
            for (size_t vi = 0; vi < vertCount; ++vi) {
                float px, py, pd;
                ProjectWorldPos(framePos.positions[vi * 3], framePos.positions[vi * 3 + 1],
                                framePos.positions[vi * 3 + 2], axes, 1.0f, px, py, pd);
                vpx[vi] = px; vpy[vi] = py; vpz[vi] = pd;
                minX = std::min(minX, px); maxX = std::max(maxX, px);
                minY = std::min(minY, py); maxY = std::max(maxY, py);
                minD = std::min(minD, pd); maxD = std::max(maxD, pd);
            }
            float spanX = std::max(1e-6f, maxX - minX), spanY = std::max(1e-6f, maxY - minY);
            const float margin = 8.0f;
            float gridScale = (kVisGrid - 2.0f * margin) / std::max(spanX, spanY);
            auto gx = [&](float x) { return (x - minX) * gridScale + margin; };
            auto gy = [&](float y) { return (y - minY) * gridScale + margin; };
            float depthEps = (maxD - minD) * 1e-4f + 1e-6f;

            std::fill(zbuf.begin(), zbuf.end(), std::numeric_limits<float>::lowest());
            // Pass 1: z-buffer with nearest (largest) depth per pixel
            for (size_t t = 0; t < triCount; ++t) {
                unsigned short idx[3] = { src.triangles[t * 3], src.triangles[t * 3 + 1], src.triangles[t * 3 + 2] };
                float X[3], Y[3], Z[3];
                for (int j = 0; j < 3; ++j) { X[j] = gx(vpx[idx[j]]); Y[j] = gy(vpy[idx[j]]); Z[j] = vpz[idx[j]]; }
                int x0 = std::max(0, (int)std::floor(std::min({X[0], X[1], X[2]})) - 1);
                int x1 = std::min(kVisGrid - 1, (int)std::ceil(std::max({X[0], X[1], X[2]})) + 1);
                int y0 = std::max(0, (int)std::floor(std::min({Y[0], Y[1], Y[2]})) - 1);
                int y1 = std::min(kVisGrid - 1, (int)std::ceil(std::max({Y[0], Y[1], Y[2]})) + 1);
                float denom = (Y[1] - Y[2]) * (X[0] - X[2]) + (X[2] - X[1]) * (Y[0] - Y[2]);
                if (std::fabs(denom) < 1e-12f) continue;
                for (int yy = y0; yy <= y1; ++yy) {
                    for (int xx = x0; xx <= x1; ++xx) {
                        float bpx = xx + 0.5f, bpy = yy + 0.5f;
                        float l0 = ((Y[1] - Y[2]) * (bpx - X[2]) + (X[2] - X[1]) * (bpy - Y[2])) / denom;
                        float l1 = ((Y[2] - Y[0]) * (bpx - X[2]) + (X[0] - X[2]) * (bpy - Y[2])) / denom;
                        float l2 = 1.0f - l0 - l1;
                        if (l0 < 0 || l1 < 0 || l2 < 0) continue;
                        float d = l0 * Z[0] + l1 * Z[1] + l2 * Z[2];
                        int pi = yy * kVisGrid + xx;
                        if (d > zbuf[pi]) zbuf[pi] = d;
                    }
                }
            }
            // Pass 2: count covered / winning pixels per triangle
            for (size_t t = 0; t < triCount; ++t) {
                unsigned short idx[3] = { src.triangles[t * 3], src.triangles[t * 3 + 1], src.triangles[t * 3 + 2] };
                float X[3], Y[3], Z[3];
                for (int j = 0; j < 3; ++j) { X[j] = gx(vpx[idx[j]]); Y[j] = gy(vpy[idx[j]]); Z[j] = vpz[idx[j]]; }
                int x0 = std::max(0, (int)std::floor(std::min({X[0], X[1], X[2]})) - 1);
                int x1 = std::min(kVisGrid - 1, (int)std::ceil(std::max({X[0], X[1], X[2]})) + 1);
                int y0 = std::max(0, (int)std::floor(std::min({Y[0], Y[1], Y[2]})) - 1);
                int y1 = std::min(kVisGrid - 1, (int)std::ceil(std::max({Y[0], Y[1], Y[2]})) + 1);
                float denom = (Y[1] - Y[2]) * (X[0] - X[2]) + (X[2] - X[1]) * (Y[0] - Y[2]);
                if (std::fabs(denom) < 1e-12f) continue;
                int cover = 0, win = 0;
                for (int yy = y0; yy <= y1; ++yy) {
                    for (int xx = x0; xx <= x1; ++xx) {
                        float bpx = xx + 0.5f, bpy = yy + 0.5f;
                        float l0 = ((Y[1] - Y[2]) * (bpx - X[2]) + (X[2] - X[1]) * (bpy - Y[2])) / denom;
                        float l1 = ((Y[2] - Y[0]) * (bpx - X[2]) + (X[0] - X[2]) * (bpy - Y[2])) / denom;
                        float l2 = 1.0f - l0 - l1;
                        if (l0 < 0 || l1 < 0 || l2 < 0) continue;
                        float d = l0 * Z[0] + l1 * Z[1] + l2 * Z[2];
                        ++cover;
                        int pi = yy * kVisGrid + xx;
                        if (d >= zbuf[pi] - depthEps) ++win;
                    }
                }
                triCoverPx[f][t] = cover;
                bool win0Now = (cover >= kVisMinCoverPx && win == 0);
                bool invisNow = win0Now && (f == 0 || prevWin0[t] != 0);
                if (invisNow) {
                    triInvisible[f][t] = 1;
                    triSortKeys[f][t] -= kInvisibleLayerOffset;
                }
                prevWin0[t] = win0Now ? 1 : 0;
            }
        }
    }

    // Step 2: For each frame, compute triangle ranks (0=back ... triCount-1=front)
    std::vector<std::vector<int>> triRanks(frameCount, std::vector<int>(triCount, 0));
    for (size_t f = 0; f < frameCount; ++f) {
        std::vector<std::pair<float, int>> depthIdx(triCount);
        for (size_t t = 0; t < triCount; ++t) {
            depthIdx[t] = { triSortKeys[f][t], static_cast<int>(t) };
        }
        std::sort(depthIdx.begin(), depthIdx.end());
        for (size_t i = 0; i < triCount; ++i) {
            triRanks[f][depthIdx[i].second] = static_cast<int>(i);
        }
    }

    // Step 3: EXACT per-frame ordering with threshold merging.
    //
    // Previous approach (boundary candidates + medoid + capped re-split) left
    // visible color blocks at long-segment tails: medoid order is only an
    // approximation, and the segment cap meant some segments still deviated
    // far from their medoid (t=14.457-14.766, t=19.605-19.729).
    //
    // Instead, walk the frames and keep a span open while every frame stays
    // within mergeThreshold (normalized Spearman footrule) of the span's FIRST
    // frame; when a frame exceeds it, close the span and open a new one at
    // that frame. By construction every frame renders with an order within
    // 2*mergeThreshold of its exact depth order (triangle inequality via the
    // span's medoid), so there is no unbounded accumulated drift. Spans can
    // be short (even 1 frame during fast rotation) — attachment switching is
    // cheap and matches what a per-frame depth sort does in 3D anyway.
    const double norm = static_cast<double>(triCount) * static_cast<double>(triCount);

    auto footrule = [&](size_t a, size_t b) -> size_t {
        // Capped contribution per triangle: a single triangle changing LAYER
        // (facing/visibility flip, rank jump ~1e6) would otherwise dominate the
        // distance and force a new cluster every frame on twisty dances. Capping
        // makes the distance measure BROAD ordering change (many triangles
        // moving) rather than a handful of layer flips; the layer-compatibility
        // check in the clustering step handles the flips that are big enough to
        // see.
        const size_t cap = triCount / 20 + 1;
        size_t c = 0;
        for (size_t t = 0; t < triCount; ++t) {
            size_t d = triRanks[a][t] > triRanks[b][t] ? (triRanks[a][t] - triRanks[b][t])
                                                       : (triRanks[b][t] - triRanks[a][t]);
            c += (d > cap) ? cap : d;
        }
        return c;
    };
    // Step 3: Representative-order clustering.
    //
    // Contiguous spans produce ~1 segment per frame on twisty dances (~37MB of
    // JSON), because the facing/visibility guards fire somewhere almost every
    // frame. But dance poses RECUR: a pose at t=3s often has nearly the same
    // triangle order as at t=11s. So instead of contiguous spans, cluster the
    // whole timeline: a frame joins an existing cluster when its LARGE-triangle
    // facing/visibility assignments match the cluster seed AND its capped
    // footrule distance to the seed is small; otherwise it starts a new
    // cluster. Each cluster becomes ONE segment attachment (triangle order of
    // its seed frame) reused at all of its frames via the attachment timeline.
    const float assignThreshold = 0.02f;  // normalized capped footrule
    struct Rep {
        size_t seed;                // representative frame (order source)
        std::vector<float> times;   // animation times assigned to this rep
    };
    std::vector<Rep> reps;
    auto layersMatch = [&](size_t a, size_t b) {
        for (size_t t = 0; t < triCount; ++t) {
            // Facing must match (both directions are dangerous: a front-facing
            // triangle in the back layer gets wrongly covered; a back-facing
            // one in the front layer wrongly covers others — the t=10.469
            // pants-block case).
            if (triBackFacing[a][t] != triBackFacing[b][t] &&
                (triCoverPx[a][t] >= 200 || triCoverPx[b][t] >= 200)) return false;
            // Invisibility is dangerous in ONE direction only: demoted at the
            // seed but visible at frame b (would be hidden in the deep back
            // layer when it should show). The reverse (visible at seed,
            // covered at b) is harmless — whatever covers it draws over it.
            if (triInvisible[a][t] && !triInvisible[b][t] &&
                (triCoverPx[a][t] >= 200 || triCoverPx[b][t] >= 200)) return false;
        }
        return true;
    };
    for (size_t f = 0; f < frameCount; ++f) {
        int bestRep = -1;
        size_t bestDist = std::numeric_limits<size_t>::max();
        int compatReps = 0;
        for (size_t r = 0; r < reps.size(); ++r) {
            if (!layersMatch(reps[r].seed, f)) continue;
            ++compatReps;
            size_t d = footrule(reps[r].seed, f);
            if (d < bestDist) {
                bestDist = d;
                bestRep = static_cast<int>(r);
            }
        }
        if (bestRep >= 0 && static_cast<double>(bestDist) / norm <= assignThreshold) {
            reps[bestRep].times.push_back(src.animatedPositions[f].time);
        } else {
            reps.push_back({ f, { src.animatedPositions[f].time } });
        }
    }

    if (reps.size() <= 1) {
        return result;  // no segmentation needed
    }

    Logger::Instance().Info("  SplitMeshByDepthSegments: " + std::to_string(reps.size()) +
        " order clusters for '" + src.name + "' (" + std::to_string(triCount) +
        " tris, " + std::to_string(frameCount) + " frames)");

    // Step 4: Emit one attachment per cluster: same vertices/UVs (linked mesh),
    // triangles sorted by the cluster seed frame's exact depth order.
    for (size_t seg = 0; seg < reps.size(); ++seg) {
        const Rep& rep = reps[seg];
        size_t medoidFrame = rep.seed;

        std::vector<std::pair<float, int>> depthIdx(triCount);
        for (size_t t = 0; t < triCount; ++t) {
            depthIdx[t] = { triSortKeys[medoidFrame][t], static_cast<int>(t) };
        }
        std::sort(depthIdx.begin(), depthIdx.end());

        // Create MeshData for this segment: same vertices/UVs (linked mesh
        // shares them), different triangle order. Non-primary spans drop
        // animatedPositions: deform is computed for s0 only and linked meshes
        // inherit it, and draw order / timeline times use the first span's
        // data. This keeps memory flat with hundreds of spans.
        MeshData segMesh = src;  // copy all data (vertices, animatedPositions, etc.)
        if (seg > 0) {
            segMesh.animatedPositions.clear();
            segMesh.animatedPositions.shrink_to_fit();
        }
        segMesh.triangles.clear();
        segMesh.triangles.reserve(triCount * 3);
        segMesh.triFlipped.clear();
        segMesh.triFlipped.reserve(triCount);
        for (size_t i = 0; i < triCount; ++i) {
            int t = depthIdx[i].second;
            segMesh.triangles.push_back(src.triangles[t * 3]);
            segMesh.triangles.push_back(src.triangles[t * 3 + 1]);
            segMesh.triangles.push_back(src.triangles[t * 3 + 2]);
            segMesh.triFlipped.push_back(hasFlipInfo ? src.triFlipped[t] : 0);
        }
        // Render list = front-facing triangles only (back layer of the medoid
        // frame removed). Spine draws slots serially, so a back-layer triangle
        // of an early-drawn slot would wrongly cover front faces of slots drawn
        // later (verified t=10.3-10.67 in Samba Dancing: arm_L back faces
        // covered the torso). The full list stays in "triangles" for standard
        // runtimes (linked-mesh inheritance keeps their current behavior).
        segMesh.renderTriangles.clear();
        segMesh.renderTriangles.reserve(triCount * 3);
        for (size_t i = 0; i < triCount; ++i) {
            int t = depthIdx[i].second;
            if (triSortKeys[medoidFrame][t] < -kBackfaceLayerOffset * 0.5f) {
                continue;  // back-facing at the medoid frame: not rendered
            }
            segMesh.renderTriangles.push_back(src.triangles[t * 3]);
            segMesh.renderTriangles.push_back(src.triangles[t * 3 + 1]);
            segMesh.renderTriangles.push_back(src.triangles[t * 3 + 2]);
        }
        segMesh.segmentIndex = static_cast<int>(seg);
        segMesh.segmentCount = static_cast<int>(reps.size());
        segMesh.segmentStartFrame = static_cast<int>(rep.seed);
        segMesh.segmentEndFrame = static_cast<int>(rep.seed + 1);
        segMesh.baseName = src.name;
        segMesh.name = src.name + "_s" + std::to_string(seg);
        segMesh.assignedTimes = rep.times;

        result.push_back(std::move(segMesh));
    }

    return result;
}

#ifdef _WIN32
static std::vector<unsigned char> ReadFileToMemory(const std::string& utf8Path) {
    std::vector<unsigned char> result;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8Path.c_str(), -1, nullptr, 0);
    if (wlen <= 0) return result;
    std::wstring wpath(wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8Path.c_str(), -1, &wpath[0], wlen);
    if (!wpath.empty() && wpath.back() == L'\0') wpath.pop_back();

    HANDLE hFile = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return result;

    LARGE_INTEGER fileSize;
    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart == 0) {
        CloseHandle(hFile);
        return result;
    }

    result.resize(static_cast<size_t>(fileSize.QuadPart));
    DWORD bytesRead = 0;
    if (!ReadFile(hFile, result.data(), static_cast<DWORD>(result.size()), &bytesRead, nullptr)) {
        result.clear();
    }
    CloseHandle(hFile);
    return result;
}

static unsigned char* LoadTextureWithUnicodePath(const std::string& path, int* w, int* h, int* channels, int desiredChannels) {
    auto data = ReadFileToMemory(path);
    if (data.empty()) return nullptr;
    return stbi_load_from_memory(data.data(), static_cast<int>(data.size()), w, h, channels, desiredChannels);
}
#endif

ConversionError SpineAtlasExporter::ExportAtlas(const AtlasData& atlas, const std::string& atlasPath, const std::string& imagePath) {
    auto file = UnicodePath::OpenOfstream(atlasPath);
    if (!file.is_open()) {
        return ConversionError(ErrorCode::JSON_WRITE_FAILED,
            ErrorCodeToString(ErrorCode::JSON_WRITE_FAILED), "Failed to create atlas file");
    }

    std::string imageName = imagePath;
    size_t lastSlash = imageName.find_last_of("/\\");
    if (lastSlash != std::string::npos) {
        imageName = imageName.substr(lastSlash + 1);
    }

    file << imageName << "\n";
    file << "size: " << atlas.width << "," << atlas.height << "\n";
    file << "format: RGBA8888\n";
    file << "filter: Linear,Linear\n";
    file << "repeat: none\n";

    bool firstRegion = true;
    for (const auto& region : atlas.regions) {
        if (!firstRegion) {
            file << "\n";
        }
        firstRegion = false;
        file << region.name << "\n";
        if (region.rotation == 90.0f) {
            file << "  rotate: true\n";
        } else {
            file << "  rotate: false\n";
        }
        file << "  xy: " << region.x << "," << region.y << "\n";
        file << "  size: " << region.width << "," << region.height << "\n";
        file << "  orig: " << region.width << "," << region.height << "\n";
        file << "  offset: 0,0\n";
        file << "  index: -1\n";
    }

    file.close();
    Logger::Instance().Info("Atlas exported: " + atlasPath);

    return ConversionError();
}

ConversionError SpineAtlasExporter::CreateAtlasFromMesh(const std::string& fbxPath, const std::string& outputDir,
                                                       const std::string& baseName, int spriteWidth, int spriteHeight,
                                                       const ProjectionConfig& projectionConfig) {
    Logger::Instance().Info("CreateAtlasFromMesh: starting");
    m_atlas.regions.clear();
    m_outputDir = outputDir;

    if (!outputDir.empty()) {
#ifdef _WIN32
        fs::create_directories(fs::path(UnicodePath::Utf8ToWide(outputDir)));
#else
        fs::create_directories(outputDir);
#endif
    }

    Logger::Instance().Info("CreateAtlasFromMesh: creating FbxManager");
    FbxManager* manager = FbxManager::Create();
    if (!manager) {
        return ConversionError(ErrorCode::FBX_SDK_INIT_FAILED,
            ErrorCodeToString(ErrorCode::FBX_SDK_INIT_FAILED), "Failed to create FbxManager");
    }

    FbxIOSettings* ios = FbxIOSettings::Create(manager, IOSROOT);
    manager->SetIOSettings(ios);

    Logger::Instance().Info("CreateAtlasFromMesh: importing FBX");
    FbxImporter* importer = FbxImporter::Create(manager, "");
    std::string safeFbxPath = UnicodePath::GetFBXSafePath(fbxPath);
    if (!importer->Initialize(safeFbxPath.c_str(), -1, ios)) {
        std::string err = importer->GetStatus().GetErrorString();
        importer->Destroy();
        manager->Destroy();
        return ConversionError(ErrorCode::FBX_LOAD_FAILED,
            ErrorCodeToString(ErrorCode::FBX_LOAD_FAILED), err);
    }

    FbxScene* scene = FbxScene::Create(manager, "");
    if (!importer->Import(scene)) {
        UnicodePath::CleanupTempFBX(safeFbxPath);
        importer->Destroy();
        scene->Destroy();
        manager->Destroy();
        return ConversionError(ErrorCode::FBX_LOAD_FAILED,
            ErrorCodeToString(ErrorCode::FBX_LOAD_FAILED), "Failed to import scene");
    }
    Logger::Instance().Info("CreateAtlasFromMesh: FBX imported");
    UnicodePath::CleanupTempFBX(safeFbxPath);

    FbxNode* rootNode = scene->GetRootNode();
    std::vector<std::string> texturePaths;
    std::vector<std::pair<int, int>> textureSizes;

    if (rootNode) {
        for (int i = 0; i < rootNode->GetChildCount(); ++i) {
            FbxNode* childNode = rootNode->GetChild(i);
            ExtractTexturesRecursive(childNode, texturePaths, textureSizes);
        }
    }

    std::string fbxDir;
    std::string fbxBaseName;
    {
        size_t lastSlash = fbxPath.find_last_of("/\\");
        if (lastSlash != std::string::npos) {
            fbxDir = fbxPath.substr(0, lastSlash);
            fbxBaseName = fbxPath.substr(lastSlash + 1);
        } else {
            fbxDir = ".";
            fbxBaseName = fbxPath;
        }
        size_t lastDot = fbxBaseName.find_last_of('.');
        if (lastDot != std::string::npos) {
            fbxBaseName = fbxBaseName.substr(0, lastDot);
        }
    }
    std::string fbmDir = fbxDir + "/" + fbxBaseName + ".fbm";

    for (auto& texPath : texturePaths) {
        std::string texFileName;
        size_t lastSlash = texPath.find_last_of("/\\");
        if (lastSlash != std::string::npos) {
            texFileName = texPath.substr(lastSlash + 1);
        } else {
            texFileName = texPath;
        }

        std::string resolvedPath = fbmDir + "/" + texFileName;
#ifdef _WIN32
        auto testData = ReadFileToMemory(resolvedPath);
        if (!testData.empty()) {
            texPath = resolvedPath;
            Logger::Instance().Info("Resolved texture path: " + texPath);
        } else {
            std::string altPath = fbxDir + "/" + texFileName;
            auto testData2 = ReadFileToMemory(altPath);
            if (!testData2.empty()) {
                texPath = altPath;
                Logger::Instance().Info("Resolved texture path (alt): " + texPath);
            } else {
                if (fs::exists(fs::path(texPath))) {
                    Logger::Instance().Info("Using original FBX texture path: " + texPath);
                } else {
                    Logger::Instance().Warn("Could not resolve texture: " + texFileName + " (tried: " + resolvedPath + ")");
                }
            }
        }
#else
        if (UnicodePath::FileExists(resolvedPath)) {
            texPath = resolvedPath;
            Logger::Instance().Info("Resolved texture path: " + texPath);
        } else {
            std::string altPath = fbxDir + "/" + texFileName;
            if (UnicodePath::FileExists(altPath)) {
                texPath = altPath;
                Logger::Instance().Info("Resolved texture path (alt): " + texPath);
            } else {
                Logger::Instance().Warn("Could not resolve texture: " + texFileName + " (tried: " + resolvedPath + ")");
            }
        }
#endif
    }

    Logger::Instance().Info("CreateAtlasFromMesh: found " + std::to_string(texturePaths.size()) + " textures");

    if (texturePaths.empty()) {
        Logger::Instance().Warn("No textures found in FBX, generating placeholder");
    }

    m_meshDataList.clear();

    Logger::Instance().Info("CreateAtlasFromMesh: converting axis system");
    FbxAxisSystem srcAxis = scene->GetGlobalSettings().GetAxisSystem();
    FbxAxisSystem dstAxis(FbxAxisSystem::eYAxis, FbxAxisSystem::eParityEven, FbxAxisSystem::eRightHanded);
    if (srcAxis != dstAxis) {
        dstAxis.ConvertScene(scene);
    }

    Logger::Instance().Info("CreateAtlasFromMesh: converting units");
    FbxSystemUnit srcUnit = scene->GetGlobalSettings().GetSystemUnit();
    if (srcUnit != FbxSystemUnit::cm) {
        FbxSystemUnit::cm.ConvertScene(scene);
    }

    Logger::Instance().Info("CreateAtlasFromMesh: collecting bones");
    std::unordered_map<std::string, int> boneNameToIndex;
    m_boneParentMap.clear();
    if (rootNode) {
        int boneIdx = 0;
        std::function<void(FbxNode*, const std::string&)> collectBones = [&](FbxNode* node, const std::string& parentName) {
            if (!node) return;
            FbxNodeAttribute* attr = node->GetNodeAttribute();
            if (attr && attr->GetAttributeType() == FbxNodeAttribute::eSkeleton) {
                boneNameToIndex[node->GetName()] = boneIdx++;
                if (!parentName.empty()) {
                    m_boneParentMap[node->GetName()] = parentName;
                }
                std::string currentName = node->GetName();
                for (int i = 0; i < node->GetChildCount(); ++i) {
                    collectBones(node->GetChild(i), currentName);
                }
            } else {
                for (int i = 0; i < node->GetChildCount(); ++i) {
                    collectBones(node->GetChild(i), parentName);
                }
            }
        };
        for (int i = 0; i < rootNode->GetChildCount(); ++i) {
            collectBones(rootNode->GetChild(i), "");
        }
    }
    Logger::Instance().Info("CreateAtlasFromMesh: found " + std::to_string(boneNameToIndex.size()) + " bones");

    ProjectionAxes axes = Projector::ComputeProjectionAxes(projectionConfig);
    float scaleFactor = projectionConfig.scaleFactor;

    if (rootNode) {
        for (int i = 0; i < rootNode->GetChildCount(); ++i) {
            ExtractMeshDataRecursive(rootNode->GetChild(i), scene, boneNameToIndex, axes, scaleFactor);
        }
    }

    Logger::Instance().Info("Extracted " + std::to_string(m_meshDataList.size()) + " mesh data sets");

    // Debug dump for draw-order analysis: writes per-part per-frame skinned
    // vertex positions (world space) plus per-segment triangle arrays and the
    // projection axes, so external tooling can replay the exact runtime draw
    // order and compare it against a ground-truth global depth sort.
    // Enabled by env var FBX2SPINE_DBG_DUMP; optional value "first:last"
    // restricts the dumped frame range. Output: <outputDir>/meshdump.txt
    if (const char* dbgEnv = std::getenv("FBX2SPINE_DBG_DUMP")) {
        size_t dumpFirst = 0, dumpLast = 0;
        bool hasRange = false;
        std::string dbgVal(dbgEnv ? dbgEnv : "");
        size_t colon = dbgVal.find(':');
        if (colon != std::string::npos) {
            dumpFirst = static_cast<size_t>(atoi(dbgVal.substr(0, colon).c_str()));
            dumpLast = static_cast<size_t>(atoi(dbgVal.substr(colon + 1).c_str()));
            hasRange = true;
        }
        std::string dumpPath = m_outputDir + "/meshdump.txt";
        auto dumpFile = UnicodePath::OpenOfstream(dumpPath);
        if (dumpFile.is_open()) {
            dumpFile << std::fixed;
            dumpFile << "[AXES] right=" << axes.rightX << "," << axes.rightY << "," << axes.rightZ
                     << " up=" << axes.upX << "," << axes.upY << "," << axes.upZ
                     << " view=" << axes.viewX << "," << axes.viewY << "," << axes.viewZ
                     << " perspective=" << (axes.perspective ? 1 : 0)
                     << " camDist=" << axes.camDist
                     << " center=" << axes.centerX << "," << axes.centerY
                     << " centerDepth=" << axes.centerDepth << "\n";
            // Vertex frames are identical across segments of one part (linked
            // meshes share vertices), so dump them once per baseName.
            std::unordered_map<std::string, bool> dumpedBase;
            for (const auto& md : m_meshDataList) {
                std::string base = md.segmentCount > 1 ? md.baseName : md.name;
                if (!dumpedBase[base]) {
                    dumpedBase[base] = true;
                    size_t frameCount = md.animatedPositions.size();
                    size_t first = hasRange ? std::min(dumpFirst, frameCount) : 0;
                    size_t last = hasRange ? std::min(dumpLast + 1, frameCount) : frameCount;
                    dumpFile << "[PART] base=" << base << " part=" << md.partName
                             << " vertCount=" << md.vertices.size()
                             << " frameCount=" << frameCount
                             << " dumpFirst=" << first << " dumpLast=" << (last > 0 ? last - 1 : 0) << "\n";
                    for (size_t f = first; f < last; ++f) {
                        const auto& fp = md.animatedPositions[f];
                        dumpFile << "[FRAME] f=" << f << " t=" << fp.time << "\n";
                        dumpFile << "[VERTS]";
                        for (size_t vi = 0; vi < md.vertices.size(); ++vi) {
                            dumpFile << " " << fp.positions[vi * 3]
                                     << "," << fp.positions[vi * 3 + 1]
                                     << "," << fp.positions[vi * 3 + 2];
                        }
                        dumpFile << "\n";
                    }
                }
                // Per-segment triangle order (what the runtime actually draws).
                dumpFile << "[SEG] name=" << md.name << " part=" << md.partName
                         << " segIdx=" << md.segmentIndex
                         << " segCount=" << md.segmentCount
                         << " startF=" << md.segmentStartFrame
                         << " endF=" << md.segmentEndFrame
                         << " triCount=" << (md.triangles.size() / 3) << "\n";
                dumpFile << "[SEGTRIS]";
                for (size_t ti = 0; ti < md.triangles.size(); ++ti) {
                    dumpFile << " " << md.triangles[ti];
                }
                dumpFile << "\n[SEGFLIP]";
                for (size_t ti = 0; ti < md.triFlipped.size(); ++ti) {
                    dumpFile << " " << static_cast<int>(md.triFlipped[ti]);
                }
                dumpFile << "\n";
            }
            Logger::Instance().Info("Debug mesh dump written to: " + dumpPath);
        }
    }


    Logger::Instance().Info("Creating atlas image...");

    struct TexInfo {
        std::string path;
        std::string name;
        int width = 0;
        int height = 0;
        unsigned char* data = nullptr;
    };
    std::vector<TexInfo> texInfos;

    for (int i = 0; i < static_cast<int>(texturePaths.size()); ++i) {
        TexInfo info;
        info.path = texturePaths[i];
        std::string texFileName = texturePaths[i];
        size_t lastSlash = texFileName.find_last_of("/\\");
        if (lastSlash != std::string::npos) {
            texFileName = texFileName.substr(lastSlash + 1);
        }
        size_t lastDot = texFileName.find_last_of('.');
        if (lastDot != std::string::npos) {
            info.name = texFileName.substr(0, lastDot);
        } else {
            info.name = texFileName;
        }

        int texChannels = 0;
        Logger::Instance().Info("Loading texture: " + info.path);
#ifdef _WIN32
        info.data = LoadTextureWithUnicodePath(info.path, &info.width, &info.height, &texChannels, 4);
#else
        info.data = stbi_load(info.path.c_str(), &info.width, &info.height, &texChannels, 4);
#endif
        if (info.data) {
            Logger::Instance().Info("Texture loaded: " + std::to_string(info.width) + "x" + std::to_string(info.height));

            // Downscale oversized textures (e.g. Mixamo 4096x4096 -> 2048x2048).
            // UVs are normalized so this does not affect mapping; it only caps
            // the atlas PNG size (24MB -> ~6MB at 2048).
            if (m_maxTextureSize > 0 &&
                (info.width > m_maxTextureSize || info.height > m_maxTextureSize)) {
                int srcW = info.width, srcH = info.height;
                float scale = static_cast<float>(m_maxTextureSize) /
                              static_cast<float>(std::max(srcW, srcH));
                int dstW = std::max(1, static_cast<int>(srcW * scale + 0.5f));
                int dstH = std::max(1, static_cast<int>(srcH * scale + 0.5f));
                std::vector<unsigned char> dst(dstW * dstH * 4);
                // Box-average resampling (area mapping), good quality for 2x/4x.
                for (int y = 0; y < dstH; ++y) {
                    int y0 = y * srcH / dstH;
                    int y1 = std::max(y0 + 1, (y + 1) * srcH / dstH);
                    for (int x = 0; x < dstW; ++x) {
                        int x0 = x * srcW / dstW;
                        int x1 = std::max(x0 + 1, (x + 1) * srcW / dstW);
                        unsigned int acc[4] = {0, 0, 0, 0};
                        for (int sy = y0; sy < y1; ++sy) {
                            for (int sx = x0; sx < x1; ++sx) {
                                const unsigned char* p = info.data + (sy * srcW + sx) * 4;
                                acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2]; acc[3] += p[3];
                            }
                        }
                        unsigned int n = static_cast<unsigned int>((x1 - x0) * (y1 - y0));
                        unsigned char* d = dst.data() + (y * dstW + x) * 4;
                        d[0] = static_cast<unsigned char>(acc[0] / n);
                        d[1] = static_cast<unsigned char>(acc[1] / n);
                        d[2] = static_cast<unsigned char>(acc[2] / n);
                        d[3] = static_cast<unsigned char>(acc[3] / n);
                    }
                }
                stbi_image_free(info.data);
                info.data = (unsigned char*)STBI_MALLOC(dst.size());
                memcpy(info.data, dst.data(), dst.size());
                info.width = dstW;
                info.height = dstH;
                Logger::Instance().Info("Texture downscaled to: " + std::to_string(dstW) + "x" + std::to_string(dstH));
            }
        } else {
            Logger::Instance().Warn("Failed to decode texture: " + info.path);
        }
        texInfos.push_back(info);
    }

    if (texInfos.empty()) {
        TexInfo info;
        info.name = "placeholder";
        info.width = spriteWidth;
        info.height = spriteHeight;
        info.data = nullptr;
        texInfos.push_back(info);
    }

    int numRegions = static_cast<int>(texInfos.size());

    struct Shelf { int y, height, currentX; };
    std::vector<Shelf> shelves;

    int atlasWidth = 0;
    int atlasHeight = 0;

    std::vector<size_t> sortedIndices(numRegions);
    for (int i = 0; i < numRegions; ++i) sortedIndices[i] = static_cast<size_t>(i);
    std::sort(sortedIndices.begin(), sortedIndices.end(), [&](size_t a, size_t b) {
        int hA = texInfos[a].height > 0 ? texInfos[a].height : spriteHeight;
        int hB = texInfos[b].height > 0 ? texInfos[b].height : spriteHeight;
        if (hA != hB) return hA > hB;
        int wA = texInfos[a].width > 0 ? texInfos[a].width : spriteWidth;
        int wB = texInfos[b].width > 0 ? texInfos[b].width : spriteWidth;
        return wA > wB;
    });

    std::vector<int> regionX(numRegions, 0);
    std::vector<int> regionY(numRegions, 0);

    for (size_t idx : sortedIndices) {
        auto& info = texInfos[idx];
        int regionW = info.width > 0 ? info.width : spriteWidth;
        int regionH = info.height > 0 ? info.height : spriteHeight;

        bool placed = false;
        for (auto& shelf : shelves) {
            if (shelf.height >= regionH && shelf.currentX + regionW <= 4096) {
                regionX[idx] = shelf.currentX;
                regionY[idx] = shelf.y;
                shelf.currentX += regionW;
                if (shelf.currentX > atlasWidth) atlasWidth = shelf.currentX;
                placed = true;
                break;
            }
        }

        if (!placed) {
            regionX[idx] = 0;
            regionY[idx] = atlasHeight;
            shelves.push_back({atlasHeight, regionH, regionW});
            atlasHeight += regionH;
            if (regionW > atlasWidth) atlasWidth = regionW;
        }
    }

    if (atlasWidth <= 0) atlasWidth = spriteWidth;
    if (atlasHeight <= 0) atlasHeight = spriteHeight;

    Logger::Instance().Info("Atlas size: " + std::to_string(atlasWidth) + "x" + std::to_string(atlasHeight) +
        " (shelf packing, " + std::to_string(shelves.size()) + " shelves)");

    std::vector<unsigned char> atlasImage(atlasWidth * atlasHeight * 4, 0);

    for (int i = 0; i < numRegions; ++i) {
        auto& info = texInfos[i];
        int regionW = info.width > 0 ? info.width : spriteWidth;
        int regionH = info.height > 0 ? info.height : spriteHeight;

        AtlasRegion region;
        region.name = info.name;
        region.x = regionX[i];
        region.y = regionY[i];
        region.width = regionW;
        region.height = regionH;
        region.pivotX = 0.5f;
        region.pivotY = 0.5f;
        m_atlas.regions.push_back(region);
        Logger::Instance().Info("Atlas region: " + region.name + " at (" + std::to_string(regionX[i]) + "," + std::to_string(regionY[i]) + ") size " + std::to_string(regionW) + "x" + std::to_string(regionH));

        if (info.data) {
            for (int y = 0; y < regionH && y < info.height; ++y) {
                for (int x = 0; x < regionW && x < info.width; ++x) {
                    int srcIdx = (y * info.width + x) * 4;
                    int destIdx = ((regionY[i] + y) * atlasWidth + (regionX[i] + x)) * 4;

                    atlasImage[destIdx + 0] = info.data[srcIdx + 0];
                    atlasImage[destIdx + 1] = info.data[srcIdx + 1];
                    atlasImage[destIdx + 2] = info.data[srcIdx + 2];
                    atlasImage[destIdx + 3] = info.data[srcIdx + 3];
                }
            }
            stbi_image_free(info.data);
            info.data = nullptr;
        }
    }

    m_atlas.width = atlasWidth;
    m_atlas.height = atlasHeight;

    std::string atlasPngPath;
    if (!outputDir.empty()) {
        atlasPngPath = outputDir + "/" + baseName + ".png";
    } else {
        atlasPngPath = baseName + ".png";
    }
    Logger::Instance().Info("Writing atlas PNG: " + atlasPngPath);
    if (WritePNG(atlasPngPath, atlasImage, atlasWidth, atlasHeight)) {
        m_atlas.imagePath = baseName + ".png";
        Logger::Instance().Info("Atlas image saved: " + atlasPngPath);
    } else {
        Logger::Instance().Error("Failed to save atlas image: " + atlasPngPath);
        importer->Destroy();
        scene->Destroy();
        manager->Destroy();
        return ConversionError(ErrorCode::SPINE_EXPORT_FAILED,
            ErrorCodeToString(ErrorCode::SPINE_EXPORT_FAILED), "Failed to write atlas PNG");
    }

    importer->Destroy();
    scene->Destroy();
    manager->Destroy();

    Logger::Instance().Info("Created atlas with " + std::to_string(m_atlas.regions.size()) + " regions");

    return ConversionError();
}

void SpineAtlasExporter::ExtractTexturesRecursive(fbxsdk::FbxNode* node, std::vector<std::string>& paths,
                                                  std::vector<std::pair<int, int>>& sizes) {
    if (!node) return;

    fbxsdk::FbxNodeAttribute* attr = node->GetNodeAttribute();
    if (attr && attr->GetAttributeType() == fbxsdk::FbxNodeAttribute::eMesh) {
        fbxsdk::FbxMesh* mesh = node->GetMesh();
        if (mesh) {
            int materialCount = node->GetMaterialCount();
            for (int i = 0; i < materialCount; ++i) {
                fbxsdk::FbxSurfaceMaterial* material = node->GetMaterial(i);
                if (material) {
                    fbxsdk::FbxProperty diffProp = material->FindProperty(fbxsdk::FbxSurfaceMaterial::sDiffuse);
                    if (diffProp.IsValid()) {
                        int texCount = diffProp.GetSrcObjectCount<fbxsdk::FbxTexture>();
                        for (int j = 0; j < texCount; ++j) {
                            fbxsdk::FbxFileTexture* tex = fbxsdk::FbxCast<fbxsdk::FbxFileTexture>(diffProp.GetSrcObject<fbxsdk::FbxTexture>(j));
                            if (tex) {
                                std::string path = tex->GetFileName();
                                paths.push_back(path);
                                Logger::Instance().Info("Found texture: " + path);
                            }
                        }
                    }
                }
            }
        }
    }

    for (int i = 0; i < node->GetChildCount(); ++i) {
        ExtractTexturesRecursive(node->GetChild(i), paths, sizes);
    }
}

void SpineAtlasExporter::ExtractMeshDataRecursive(fbxsdk::FbxNode* node, fbxsdk::FbxScene* scene,
                                                   const std::unordered_map<std::string, int>& boneNameToIndex,
                                                   const ProjectionAxes& axes, float scaleFactor) {
    if (!node) return;

    fbxsdk::FbxNodeAttribute* attr = node->GetNodeAttribute();
    if (attr && attr->GetAttributeType() == fbxsdk::FbxNodeAttribute::eMesh) {
        Logger::Instance().Info("ExtractMeshDataRecursive: found mesh node '" + std::string(node->GetName()) + "'");

        fbxsdk::FbxMesh* mesh = node->GetMesh();
        if (!mesh) {
            for (int i = 0; i < node->GetChildCount(); ++i) {
                ExtractMeshDataRecursive(node->GetChild(i), scene, boneNameToIndex, axes, scaleFactor);
            }
            return;
        }

        Logger::Instance().Info("  Triangulating mesh...");
        FbxGeometryConverter converter(scene->GetFbxManager());
        FbxNodeAttribute* triAttr = converter.Triangulate(attr, true, true);
        if (triAttr && triAttr->GetAttributeType() == FbxNodeAttribute::eMesh) {
            mesh = static_cast<FbxMesh*>(triAttr);
        }
        Logger::Instance().Info("  Triangulation done.");

        int polyCount = mesh->GetPolygonCount();
        Logger::Instance().Info("  Polygon count: " + std::to_string(polyCount));
        if (polyCount == 0) {
            for (int i = 0; i < node->GetChildCount(); ++i) {
                ExtractMeshDataRecursive(node->GetChild(i), scene, boneNameToIndex, axes, scaleFactor);
            }
            return;
        }

        int ctrlPointCount = mesh->GetControlPointsCount();
        const FbxVector4* ctrlPoints = mesh->GetControlPoints();

        FbxGeometryElementUV* uvElem = nullptr;
        for (int li = 0; li < mesh->GetElementUVCount(); ++li) {
            uvElem = mesh->GetElementUV(li);
            if (uvElem->GetMappingMode() == FbxGeometryElement::eByPolygonVertex) break;
        }

        int skinCount = mesh->GetDeformerCount(FbxDeformer::eSkin);
        std::vector<std::vector<MeshBoneWeight>> vertexBoneWeights(ctrlPointCount);
        std::unordered_map<std::string, FbxAMatrix> boneBindWorldMatrices;
        std::unordered_map<std::string, FbxNode*> boneLinkNodes;
        FbxAMatrix meshBindMatrix;
        std::vector<FbxVector4> skinnedPositions(ctrlPointCount);
        bool hasSkinnedPositions = false;

        for (int cpIdx = 0; cpIdx < ctrlPointCount; ++cpIdx) {
            skinnedPositions[cpIdx] = meshBindMatrix.MultT(ctrlPoints[cpIdx]);
        }

        if (skinCount > 0) {
            Logger::Instance().Info("  Processing skin deformers...");
            FbxSkin* skin = static_cast<FbxSkin*>(mesh->GetDeformer(0, FbxDeformer::eSkin));
            if (skin) {
                int clusterCount = skin->GetClusterCount();
                Logger::Instance().Info("  Cluster count: " + std::to_string(clusterCount));

                if (clusterCount > 0) {
                    FbxCluster* firstCluster = skin->GetCluster(0);
                    if (firstCluster) {
                        firstCluster->GetTransformMatrix(meshBindMatrix);
                        Logger::Instance().Info("  Got mesh bind matrix from first cluster");
                    }
                }

                for (int cpIdx = 0; cpIdx < ctrlPointCount; ++cpIdx) {
                    skinnedPositions[cpIdx] = meshBindMatrix.MultT(ctrlPoints[cpIdx]);
                }

                for (int ci = 0; ci < clusterCount; ++ci) {
                    FbxCluster* cluster = skin->GetCluster(ci);
                    if (!cluster) continue;
                    FbxNode* linkNode = cluster->GetLink();
                    if (!linkNode) continue;

                    std::string boneName = linkNode->GetName();

                    FbxAMatrix boneBindMatrix;
                    cluster->GetTransformLinkMatrix(boneBindMatrix);
                    boneBindWorldMatrices[boneName] = boneBindMatrix;
                    boneLinkNodes[boneName] = linkNode;

                    int* indices = cluster->GetControlPointIndices();
                    double* weights = cluster->GetControlPointWeights();
                    int idxCount = cluster->GetControlPointIndicesCount();
                    Logger::Instance().Info("  Cluster '" + boneName + "': " + std::to_string(idxCount) + " vertices");

                    for (int wi = 0; wi < idxCount; ++wi) {
                        int cpIdx = indices[wi];
                        if (cpIdx < 0 || cpIdx >= ctrlPointCount) continue;
                        float w = static_cast<float>(weights[wi]);
                        if (w < 0.001f) continue;

                        FbxVector4 worldPos = meshBindMatrix.MultT(ctrlPoints[cpIdx]);

                        MeshBoneWeight mbw;
                        mbw.boneName = boneName;
                        mbw.weight = w;
                        mbw.worldX = static_cast<float>(worldPos[0]);
                        mbw.worldY = static_cast<float>(worldPos[1]);
                        mbw.worldZ = static_cast<float>(worldPos[2]);
                        mbw.bindWorldX = static_cast<float>(worldPos[0]);
                        mbw.bindWorldY = static_cast<float>(worldPos[1]);
                        mbw.bindWorldZ = static_cast<float>(worldPos[2]);
                        vertexBoneWeights[cpIdx].push_back(mbw);
                    }
                }
                Logger::Instance().Info("  Skin processing done, normalizing weights...");

                for (auto& vw : vertexBoneWeights) {
                    float total = 0.0f;
                    for (const auto& w : vw) total += w.weight;
                    if (total > 0.0f) {
                        for (auto& w : vw) w.weight /= total;
                    }
                    std::sort(vw.begin(), vw.end(), [](const MeshBoneWeight& a, const MeshBoneWeight& b) {
                        return a.weight > b.weight;
                    });
                    if (vw.size() > 4) vw.resize(4);
                    total = 0.0f;
                    for (const auto& w : vw) total += w.weight;
                    if (total > 0.0f) {
                        for (auto& w : vw) w.weight /= total;
                    }
                }
                Logger::Instance().Info("  Weights normalized");

                Logger::Instance().Info("  Computing skinned vertex positions at time 0...");
                FbxTime time0;
                time0.SetSecondDouble(0.0);

                std::unordered_map<std::string, FbxAMatrix> boneTime0World;
                for (const auto& [boneName, linkNode] : boneLinkNodes) {
                    boneTime0World[boneName] = linkNode->EvaluateGlobalTransform(time0);
                }

                for (int cpIdx = 0; cpIdx < ctrlPointCount; ++cpIdx) {
                    if (vertexBoneWeights[cpIdx].empty()) {
                        skinnedPositions[cpIdx] = meshBindMatrix.MultT(ctrlPoints[cpIdx]);
                        continue;
                    }
                    FbxVector4 pos(0, 0, 0, 1);
                    float totalWeight = 0;
                    for (const auto& bw : vertexBoneWeights[cpIdx]) {
                        auto bindIt = boneBindWorldMatrices.find(bw.boneName);
                        auto time0It = boneTime0World.find(bw.boneName);
                        if (bindIt != boneBindWorldMatrices.end() && time0It != boneTime0World.end()) {
                            FbxAMatrix bindInverse = bindIt->second.Inverse();
                            FbxAMatrix skinTransform = time0It->second * bindInverse * meshBindMatrix;
                            FbxVector4 contrib = skinTransform.MultT(ctrlPoints[cpIdx]);
                            pos[0] += bw.weight * contrib[0];
                            pos[1] += bw.weight * contrib[1];
                            pos[2] += bw.weight * contrib[2];
                            totalWeight += bw.weight;
                        }
                    }
                    // Normalize if weights were skipped
                    if (totalWeight > 0.0001f && totalWeight < 0.9999f) {
                        float invTW = 1.0f / totalWeight;
                        pos[0] *= invTW;
                        pos[1] *= invTW;
                        pos[2] *= invTW;
                    }
                    skinnedPositions[cpIdx] = pos;
                    for (auto& bw : vertexBoneWeights[cpIdx]) {
                        bw.worldX = static_cast<float>(pos[0]);
                        bw.worldY = static_cast<float>(pos[1]);
                        bw.worldZ = static_cast<float>(pos[2]);
                    }
                }
                hasSkinnedPositions = true;
                Logger::Instance().Info("  Skinned positions computed");
            }
        }

        Logger::Instance().Info("  Extracting texture name...");
        std::string textureName;
        int materialCount = node->GetMaterialCount();
        Logger::Instance().Info("  Material count: " + std::to_string(materialCount));
        for (int mi = 0; mi < materialCount && textureName.empty(); ++mi) {
            FbxSurfaceMaterial* material = node->GetMaterial(mi);
            if (material) {
                Logger::Instance().Info("  Checking material: " + std::string(material->GetName()));
                FbxProperty diffProp = material->FindProperty(FbxSurfaceMaterial::sDiffuse);
                if (diffProp.IsValid()) {
                    int texCount = diffProp.GetSrcObjectCount<FbxTexture>();
                    Logger::Instance().Info("  Diffuse texture count: " + std::to_string(texCount));
                    for (int ti = 0; ti < texCount && textureName.empty(); ++ti) {
                        FbxFileTexture* tex = FbxCast<FbxFileTexture>(diffProp.GetSrcObject<FbxTexture>(ti));
                        if (tex) {
                            std::string texFileName = tex->GetFileName();
                            Logger::Instance().Info("  Texture file: " + texFileName);
                            size_t lastSlash = texFileName.find_last_of("/\\");
                            if (lastSlash != std::string::npos) {
                                texFileName = texFileName.substr(lastSlash + 1);
                            }
                            size_t lastDot = texFileName.find_last_of('.');
                            if (lastDot != std::string::npos) {
                                textureName = texFileName.substr(0, lastDot);
                            } else {
                                textureName = texFileName;
                            }
                        }
                    }
                }
            }
        }
        Logger::Instance().Info("  Texture name: " + (textureName.empty() ? "(none)" : textureName));

        MeshData meshData;
        meshData.name = node->GetName();
        meshData.textureName = textureName;

        std::vector<MeshVertexData> meshVertices;
        std::vector<unsigned short> meshTriangles;

        struct VertKey {
            int cpIdx;
            float u, v;
            bool operator==(const VertKey& o) const { return cpIdx == o.cpIdx && std::abs(u - o.u) < 0.0001f && std::abs(v - o.v) < 0.0001f; }
        };
        struct VertKeyHash {
            size_t operator()(const VertKey& k) const { return std::hash<int>()(k.cpIdx) ^ (std::hash<float>()(k.u) << 1) ^ (std::hash<float>()(k.v) << 2); }
        };
        std::unordered_map<VertKey, int, VertKeyHash> vertMap;

        Logger::Instance().Info("  Processing triangles with depth sorting...");
        int frontFaceCount = 0;
        int keptBackFaceCount = 0;
        int culledCount = 0;
        int vertexIdx = 0;
        struct TriWithDepth {
            unsigned short i0, i1, i2;
            float depth;
            unsigned char flipped;  // winding was flipped (was back-facing at export)
        };
        std::vector<TriWithDepth> trisSort;
        for (int pi = 0; pi < polyCount; ++pi) {
            int polySize = mesh->GetPolygonSize(pi);
            if (polySize != 3) continue;

            int idx0 = mesh->GetPolygonVertex(pi, 0);
            int idx1 = mesh->GetPolygonVertex(pi, 1);
            int idx2 = mesh->GetPolygonVertex(pi, 2);

            if (idx0 < 0 || idx0 >= ctrlPointCount || idx1 < 0 || idx1 >= ctrlPointCount || idx2 < 0 || idx2 >= ctrlPointCount) continue;

            FbxVector4 wp0 = skinnedPositions[idx0];
            FbxVector4 wp1 = skinnedPositions[idx1];
            FbxVector4 wp2 = skinnedPositions[idx2];

            FbxVector4 e1 = wp1 - wp0;
            FbxVector4 e2 = wp2 - wp0;

            double nx = e1[1] * e2[2] - e1[2] * e2[1];
            double ny = e1[2] * e2[0] - e1[0] * e2[2];
            double nz = e1[0] * e2[1] - e1[1] * e2[0];
            double area3d = sqrt(nx*nx + ny*ny + nz*nz);

            double dotNV = nx * axes.viewX + ny * axes.viewY + nz * axes.viewZ;

            bool isFrontFace = (dotNV >= 0);
            bool keepTriangle = true;

            // Keep all triangles (no backface culling) - deform animation handles per-frame vertex positions
            if (isFrontFace) {
                frontFaceCount++;
            } else {
                keptBackFaceCount++;
            }

            if (!keepTriangle) continue;

            float avgDepth;
            {
                float d0 = static_cast<float>(wp0[0]*axes.viewX + wp0[1]*axes.viewY + wp0[2]*axes.viewZ);
                float d1 = static_cast<float>(wp1[0]*axes.viewX + wp1[1]*axes.viewY + wp1[2]*axes.viewZ);
                float d2 = static_cast<float>(wp2[0]*axes.viewX + wp2[1]*axes.viewY + wp2[2]*axes.viewZ);
                // Use average depth as sort key. Max-depth (closest vertex) causes
                // "scattered speckle" artifacts: a triangle with one near vertex
                // but most area far away draws last and wrongly covers nearer
                // triangles. Average depth is more stable.
                avgDepth = (d0 + d1 + d2) / 3.0f;
            }

            unsigned short triVertIndices[3];
            int triCpIndices[3] = {idx0, idx1, idx2};
            FbxVector4 triWorldPos[3] = {wp0, wp1, wp2};
            for (int vi = 0; vi < 3; ++vi) {
                int cpIdx = triCpIndices[vi];
                float u = 0.0f, v = 0.0f;
                if (uvElem) {
                    int uvIdx = (uvElem->GetReferenceMode() == FbxGeometryElement::eIndexToDirect)
                        ? uvElem->GetIndexArray().GetAt(pi * 3 + vi)
                        : pi * 3 + vi;
                    FbxVector2 uvVal = uvElem->GetDirectArray().GetAt(uvIdx);
                    u = static_cast<float>(uvVal[0]);
                    v = static_cast<float>(uvVal[1]);
                }

                VertKey key{cpIdx, u, v};
                auto it = vertMap.find(key);
                if (it != vertMap.end()) {
                    triVertIndices[vi] = static_cast<unsigned short>(it->second);
                } else {
                    FbxVector4 worldPos = triWorldPos[vi];

                    MeshVertexData mvd;
                    mvd.x = static_cast<float>(worldPos[0]);
                    mvd.y = static_cast<float>(worldPos[1]);
                    mvd.u = u;
                    mvd.v = v;
                    mvd.boneWeights = vertexBoneWeights[cpIdx];
                    mvd.cpIdx = cpIdx;

                    meshVertices.push_back(mvd);
                    vertMap[key] = vertexIdx;
                    triVertIndices[vi] = static_cast<unsigned short>(vertexIdx);
                    vertexIdx++;
                }
            }

            if (!isFrontFace) {
                std::swap(triVertIndices[1], triVertIndices[2]);
            }

            trisSort.push_back({triVertIndices[0], triVertIndices[1], triVertIndices[2], avgDepth,
                                 static_cast<unsigned char>(isFrontFace ? 0 : 1)});
        }

        // Sort by depth (back to front).
        std::sort(trisSort.begin(), trisSort.end(),
            [](const TriWithDepth& a, const TriWithDepth& b) { return a.depth < b.depth; });

        meshTriangles.clear();
        meshTriangles.reserve(trisSort.size() * 3);
        meshData.triFlipped.clear();
        meshData.triFlipped.reserve(trisSort.size());
        for (const auto& td : trisSort) {
            meshTriangles.push_back(td.i0);
            meshTriangles.push_back(td.i1);
            meshTriangles.push_back(td.i2);
            meshData.triFlipped.push_back(td.flipped);
        }

        Logger::Instance().Info("  Front-face: " + std::to_string(frontFaceCount) +
            ", Kept back-face: " + std::to_string(keptBackFaceCount) +
            ", Culled: " + std::to_string(culledCount));

        meshData.vertices = std::move(meshVertices);
        meshData.triangles = std::move(meshTriangles);

        // Compute per-frame skinned positions using FBX LBS (correct matrix math with scale)
        if (hasSkinnedPositions && !boneLinkNodes.empty()) {
            int animStackCount = scene->GetSrcObjectCount<FbxAnimStack>();
            if (animStackCount > 0) {
                FbxAnimStack* animStack = scene->GetSrcObject<FbxAnimStack>(0);
                FbxTakeInfo* takeInfo = scene->GetTakeInfo(animStack->GetName());
                if (takeInfo) {
                    FbxTime startTime = takeInfo->mLocalTimeSpan.GetStart();
                    FbxTime endTime = takeInfo->mLocalTimeSpan.GetStop();
                    double duration = endTime.GetSecondDouble() - startTime.GetSecondDouble();
                    double sampleRate = 30.0;
                    int frameCount = static_cast<int>(duration * sampleRate) + 1;

                    Logger::Instance().Info("  Computing per-frame skinned positions: " + std::to_string(frameCount) + " frames");

                    for (int frameIdx = 0; frameIdx < frameCount; ++frameIdx) {
                        FbxTime t;
                        t.SetSecondDouble(startTime.GetSecondDouble() + static_cast<double>(frameIdx) / sampleRate);

                        std::unordered_map<std::string, FbxAMatrix> boneFrameWorld;
                        for (const auto& [boneName, linkNode] : boneLinkNodes) {
                            boneFrameWorld[boneName] = linkNode->EvaluateGlobalTransform(t);
                        }

                        AnimatedFramePositions framePos;
                        framePos.time = static_cast<float>(t.GetSecondDouble() - startTime.GetSecondDouble());
                        framePos.positions.resize(meshData.vertices.size() * 3);

                        for (size_t vi = 0; vi < meshData.vertices.size(); ++vi) {
                            const auto& mvd = meshData.vertices[vi];
                            int cpIdx = mvd.cpIdx;

                            if (cpIdx < 0 || cpIdx >= ctrlPointCount || mvd.boneWeights.empty()) {
                                FbxVector4 pos = meshBindMatrix.MultT(ctrlPoints[cpIdx >= 0 ? cpIdx : 0]);
                                framePos.positions[vi * 3] = static_cast<float>(pos[0]);
                                framePos.positions[vi * 3 + 1] = static_cast<float>(pos[1]);
                                framePos.positions[vi * 3 + 2] = static_cast<float>(pos[2]);
                                continue;
                            }

                            FbxVector4 pos(0, 0, 0, 1);
                            float totalWeight = 0;
                            for (const auto& bw : mvd.boneWeights) {
                                auto bindIt = boneBindWorldMatrices.find(bw.boneName);
                                auto frameIt = boneFrameWorld.find(bw.boneName);
                                if (bindIt != boneBindWorldMatrices.end() && frameIt != boneFrameWorld.end()) {
                                    FbxAMatrix bindInverse = bindIt->second.Inverse();
                                    FbxAMatrix skinTransform = frameIt->second * bindInverse * meshBindMatrix;
                                    FbxVector4 contrib = skinTransform.MultT(ctrlPoints[cpIdx]);
                                    pos[0] += bw.weight * contrib[0];
                                    pos[1] += bw.weight * contrib[1];
                                    pos[2] += bw.weight * contrib[2];
                                    totalWeight += bw.weight;
                                }
                            }
                            // Normalize if weights were skipped
                            if (totalWeight > 0.0001f && totalWeight < 0.9999f) {
                                float invTW = 1.0f / totalWeight;
                                pos[0] *= invTW;
                                pos[1] *= invTW;
                                pos[2] *= invTW;
                            }
                            framePos.positions[vi * 3] = static_cast<float>(pos[0]);
                            framePos.positions[vi * 3 + 1] = static_cast<float>(pos[1]);
                            framePos.positions[vi * 3 + 2] = static_cast<float>(pos[2]);
                        }

                        meshData.animatedPositions.push_back(std::move(framePos));
                    }
                    Logger::Instance().Info("  Per-frame skinned positions computed: " + std::to_string(meshData.animatedPositions.size()) + " frames");
                }
            }
        }

        // Re-sort triangles by animation-averaged depth.
        // T0-only depth sorting becomes wrong when the pose changes during animation
        // (e.g. head turn swaps hair/face depth order). Averaging depth across all
        // frames gives a draw order that better matches the overall animation.
        if (!meshData.animatedPositions.empty() && !meshData.triangles.empty()) {
            size_t triCount = meshData.triangles.size() / 3;
            std::vector<TriWithDepth> trisAvg;
            trisAvg.reserve(triCount);

            for (size_t ti = 0; ti < triCount; ++ti) {
                unsigned short i0 = meshData.triangles[ti * 3];
                unsigned short i1 = meshData.triangles[ti * 3 + 1];
                unsigned short i2 = meshData.triangles[ti * 3 + 2];

                double depthSum = 0.0;
                for (const auto& framePos : meshData.animatedPositions) {
                    float d0 = framePos.positions[i0 * 3]     * axes.viewX + framePos.positions[i0 * 3 + 1] * axes.viewY + framePos.positions[i0 * 3 + 2] * axes.viewZ;
                    float d1 = framePos.positions[i1 * 3]     * axes.viewX + framePos.positions[i1 * 3 + 1] * axes.viewY + framePos.positions[i1 * 3 + 2] * axes.viewZ;
                    float d2 = framePos.positions[i2 * 3]     * axes.viewX + framePos.positions[i2 * 3 + 1] * axes.viewY + framePos.positions[i2 * 3 + 2] * axes.viewZ;
                    // Use average depth (not max) to avoid scattered speckle artifacts.
                    float triAvgDepth = (d0 + d1 + d2) / 3.0f;
                    depthSum += triAvgDepth;
                }
                float avgDepth = static_cast<float>(depthSum / static_cast<double>(meshData.animatedPositions.size()));
                unsigned char flipped = (ti < meshData.triFlipped.size()) ? meshData.triFlipped[ti] : 0;
                trisAvg.push_back({i0, i1, i2, avgDepth, flipped});
            }

            std::sort(trisAvg.begin(), trisAvg.end(),
                [](const TriWithDepth& a, const TriWithDepth& b) { return a.depth < b.depth; });

            meshData.triangles.clear();
            meshData.triangles.reserve(trisAvg.size() * 3);
            meshData.triFlipped.clear();
            meshData.triFlipped.reserve(trisAvg.size());
            for (const auto& td : trisAvg) {
                meshData.triangles.push_back(td.i0);
                meshData.triangles.push_back(td.i1);
                meshData.triangles.push_back(td.i2);
                meshData.triFlipped.push_back(td.flipped);
            }

            Logger::Instance().Info("  Re-sorted triangles by animation-averaged depth (" + std::to_string(triCount) + " tris)");
        }

        // Split mesh by body part (head, torso, arm_L, arm_R, leg_L, leg_R).
        // Each part becomes an independent mesh attachment with its own slot,
        // so triangles from different body parts never mix in the depth sort.
        // This eliminates scattered wrong-colored triangle artifacts.
        //
        // NOTE: Front/back facing separation was removed because it caused
        // "double head" ghosting artifacts. When a body part rotates (e.g. head
        // turns around), both the front mesh (face) and back mesh (back of head)
        // are still drawn. Spine cannot hide a mesh attachment per-frame, so the
        // front mesh shows through the back mesh, creating a ghost image.
        // The draw order animation can swap which draws on top, but both are
        // always visible, which is the root cause of the ghosting.
        if (!meshData.vertices.empty()) {
            // Group triangles by body part only (no front/back separation).
            std::unordered_map<std::string, std::vector<size_t>> partToTriIndices;
            size_t totalTriCount = meshData.triangles.size() / 3;
            for (size_t ti = 0; ti < totalTriCount; ++ti) {
                unsigned short i0 = meshData.triangles[ti * 3];
                unsigned short i1 = meshData.triangles[ti * 3 + 1];
                unsigned short i2 = meshData.triangles[ti * 3 + 2];

                // Find dominant bone of this triangle (highest weight among 3 vertices)
                float maxBoneWeight = -1.0f;
                std::string dominantBone;
                unsigned short vIdxArr[3] = {i0, i1, i2};
                for (int vi = 0; vi < 3; ++vi) {
                    unsigned short vIdx = vIdxArr[vi];
                    if (vIdx < meshData.vertices.size() && !meshData.vertices[vIdx].boneWeights.empty()) {
                        const auto& bw = meshData.vertices[vIdx].boneWeights[0];
                        if (bw.weight > maxBoneWeight) {
                            maxBoneWeight = bw.weight;
                            dominantBone = bw.boneName;
                        }
                    }
                }
                std::string partName = GetPartNameFromBoneName(dominantBone);

                partToTriIndices[partName].push_back(ti);
            }

            // Create a MeshData for each part
            for (const auto& kv : partToTriIndices) {
                const std::string& partName = kv.first;
                const std::vector<size_t>& triIndices = kv.second;

                MeshData partMesh;
                partMesh.name = meshData.name + "_" + partName;
                partMesh.textureName = meshData.textureName;
                partMesh.textureWidth = meshData.textureWidth;
                partMesh.textureHeight = meshData.textureHeight;
                partMesh.partName = partName;

                // Remap vertices and build reverse mapping for animatedPositions
                std::unordered_map<unsigned short, unsigned short> oldToNewVertIdx;
                std::vector<unsigned short> newToOldVertIdx;
                for (size_t ti : triIndices) {
                    for (int vi = 0; vi < 3; ++vi) {
                        unsigned short oldIdx = meshData.triangles[ti * 3 + vi];
                        if (oldToNewVertIdx.find(oldIdx) == oldToNewVertIdx.end()) {
                            unsigned short newIdx = static_cast<unsigned short>(partMesh.vertices.size());
                            oldToNewVertIdx[oldIdx] = newIdx;
                            newToOldVertIdx.push_back(oldIdx);
                            partMesh.vertices.push_back(meshData.vertices[oldIdx]);
                        }
                    }
                }

                // Build triangles with new vertex indices
                for (size_t ti : triIndices) {
                    for (int vi = 0; vi < 3; ++vi) {
                        unsigned short oldIdx = meshData.triangles[ti * 3 + vi];
                        partMesh.triangles.push_back(oldToNewVertIdx[oldIdx]);
                    }
                    partMesh.triFlipped.push_back(
                        (ti < meshData.triFlipped.size()) ? meshData.triFlipped[ti] : 0);
                }

                // Find dominant bone of this part (most common among vertices)
                std::unordered_map<std::string, int> boneCount;
                for (const auto& v : partMesh.vertices) {
                    if (!v.boneWeights.empty()) {
                        boneCount[v.boneWeights[0].boneName]++;
                    }
                }
                std::string partDominantBone;
                int maxCount = 0;
                for (const auto& bc : boneCount) {
                    if (bc.second > maxCount) {
                        maxCount = bc.second;
                        partDominantBone = bc.first;
                    }
                }
                partMesh.dominantBone = partDominantBone;

                // Split animatedPositions using reverse vertex mapping
                if (!meshData.animatedPositions.empty()) {
                    partMesh.animatedPositions.resize(meshData.animatedPositions.size());
                    for (size_t fi = 0; fi < meshData.animatedPositions.size(); ++fi) {
                        partMesh.animatedPositions[fi].time = meshData.animatedPositions[fi].time;
                        partMesh.animatedPositions[fi].positions.resize(partMesh.vertices.size() * 3);
                        for (size_t vi = 0; vi < partMesh.vertices.size(); ++vi) {
                            unsigned short oldIdx = newToOldVertIdx[vi];
                            partMesh.animatedPositions[fi].positions[vi * 3]     = meshData.animatedPositions[fi].positions[oldIdx * 3];
                            partMesh.animatedPositions[fi].positions[vi * 3 + 1] = meshData.animatedPositions[fi].positions[oldIdx * 3 + 1];
                            partMesh.animatedPositions[fi].positions[vi * 3 + 2] = meshData.animatedPositions[fi].positions[oldIdx * 3 + 2];
                        }
                    }
                }

                // Calculate animation-averaged depth for slot draw order
                if (!partMesh.animatedPositions.empty() && !partMesh.vertices.empty()) {
                    double depthSum = 0.0;
                    for (const auto& framePos : partMesh.animatedPositions) {
                        double frameDepthSum = 0.0;
                        for (size_t vi = 0; vi < partMesh.vertices.size(); ++vi) {
                            frameDepthSum += framePos.positions[vi * 3]     * axes.viewX +
                                           framePos.positions[vi * 3 + 1] * axes.viewY +
                                           framePos.positions[vi * 3 + 2] * axes.viewZ;
                        }
                        depthSum += frameDepthSum / static_cast<double>(partMesh.vertices.size());
                    }
                    partMesh.avgDepth = static_cast<float>(depthSum / static_cast<double>(partMesh.animatedPositions.size()));
                }

                // NOTE: 3D-connectivity sub-splitting is intentionally disabled.
                // It produced 33 tiny components whose per-frame draw-order
                // rearrangement introduced holes (missing body parts) and
                // white color-block contamination on the face/mouth in many
                // frames. Keeping each body part as a single mesh attachment
                // (6 slots total) gives a more stable render.
                //
                // Depth-segment splitting: split the part mesh into multiple
                // segments (each with a different triangle order optimized for
                // that segment's frame range). An attachment timeline will
                // switch between segments at runtime to fix color block
                // artifacts caused by per-frame depth ordering changes.
                //
                // Segment cap: the config value (default 4) acts as a FLOOR;
                // parts are auto-raised to complexity-based caps that were
                // validated color-block-free (head 2155 tris -> 28 segments,
                // torso 823 -> 16, limbs 267-704 -> 10). Perspective projection
                // magnifies near parts (up to ~1.5x), which amplifies the
                // visibility of fixed-order errors, so rotating parts need the
                // finer caps. Segments share vertices/UVs/deform via linked
                // meshes, so extra segments only cost triangle-index arrays.
                // Setting maxDepthSegments=1 still disables segmentation.
                const size_t triCount = partMesh.triangles.size() / 3;
                int kMaxDepthSegments = std::max(1, m_maxDepthSegments);
                if (kMaxDepthSegments > 1 && triCount >= 200) {
                    std::string lowerPart = partName;
                    std::transform(lowerPart.begin(), lowerPart.end(), lowerPart.begin(),
                                   [](unsigned char c) { return static_cast<char>(::tolower(c)); });
                    int complexityCap = 10; // limbs / default
                    if (lowerPart.find("head") != std::string::npos) {
                        complexityCap = 28;
                    } else if (lowerPart.find("torso") != std::string::npos ||
                               lowerPart.find("body") != std::string::npos) {
                        complexityCap = 16;
                    }
                    kMaxDepthSegments = std::max(kMaxDepthSegments, complexityCap);
                }
                auto segMeshes = SplitMeshByDepthSegments(partMesh, axes, kMaxDepthSegments, m_depthBucketSize);
                if (segMeshes.empty()) {
                    m_meshDataList.push_back(std::move(partMesh));
                    Logger::Instance().Info("  Split part '" + partName + "': " +
                        std::to_string(m_meshDataList.back().vertices.size()) + " vertices, " +
                        std::to_string(m_meshDataList.back().triangles.size() / 3) + " triangles" +
                        ", dominantBone='" + m_meshDataList.back().dominantBone + "'" +
                        ", avgDepth=" + std::to_string(m_meshDataList.back().avgDepth));
                } else {
                    Logger::Instance().Info("  Split part '" + partName + "': " +
                        std::to_string(partMesh.vertices.size()) + " vertices, " +
                        std::to_string(partMesh.triangles.size() / 3) + " triangles" +
                        ", dominantBone='" + partMesh.dominantBone + "'" +
                        ", avgDepth=" + std::to_string(partMesh.avgDepth) +
                        " -> " + std::to_string(segMeshes.size()) + " depth segments");
                    for (auto& sm : segMeshes) {
                        m_meshDataList.push_back(std::move(sm));
                    }
                }
            }

            Logger::Instance().Info("Extracted mesh '" + meshData.name + "' split into " +
                std::to_string(partToTriIndices.size()) + " parts (" +
                std::to_string(frontFaceCount + keptBackFaceCount) + "/" + std::to_string(polyCount) + " triangles total)");
        }
    }

    for (int i = 0; i < node->GetChildCount(); ++i) {
        ExtractMeshDataRecursive(node->GetChild(i), scene, boneNameToIndex, axes, scaleFactor);
    }
}

bool SpineAtlasExporter::WritePNG(const std::string& filepath, const std::vector<unsigned char>& data, int width, int height) {
    std::string normalizedPath = filepath;
    for (auto& c : normalizedPath) {
        if (c == '/') c = '\\';
    }
    std::string dir;
    size_t lastSlash = normalizedPath.find_last_of("/\\");
    if (lastSlash != std::string::npos) {
        dir = normalizedPath.substr(0, lastSlash);
#ifdef _WIN32
        std::wstring wdir = UnicodePath::Utf8ToWide(dir);
        fs::create_directories(fs::path(wdir));
#else
        fs::create_directories(dir);
#endif
    }

#ifdef _WIN32
    std::vector<unsigned char> pngBuffer;
    int result = stbi_write_png_to_func(
        [](void* context, void* pngData, int size) {
            auto* buf = static_cast<std::vector<unsigned char>*>(context);
            auto* bytes = static_cast<const unsigned char*>(pngData);
            buf->insert(buf->end(), bytes, bytes + size);
        }, &pngBuffer, width, height, 4, data.data(), width * 4);
    if (result == 0 || pngBuffer.empty()) {
        Logger::Instance().Error("stbi_write_png failed for: " + filepath);
        return false;
    }
    auto ofs = UnicodePath::OpenOfstream(normalizedPath, std::ios::binary);
    if (!ofs.is_open()) {
        Logger::Instance().Error("WritePNG: ofstream failed for: " + filepath);
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(pngBuffer.data()), pngBuffer.size());
    ofs.close();
    Logger::Instance().Info("WritePNG: wrote " + std::to_string(width) + "x" + std::to_string(height) + " (" + std::to_string(pngBuffer.size()) + " bytes) to " + filepath);
    return true;
#else
    int result = stbi_write_png(filepath.c_str(), width, height, 4, data.data(), width * 4);
    if (result == 0) {
        Logger::Instance().Error("stbi_write_png failed for: " + filepath);
    }
    return result != 0;
#endif
}
