#include "Retargeter.h"
#include "Logger.h"
#include "ErrorCode.h"
#include "MathUtils.h"
#include "UnicodePath.h"
#include <fstream>
#include <sstream>
#include <cmath>

ConversionError Retargeter::LoadMapping(const std::string& filepath) {
    auto file = UnicodePath::OpenIfstream(filepath);
    if (!file.is_open()) {
        return ConversionError(ErrorCode::MAPPING_FILE_NOT_FOUND,
            ErrorCodeToString(ErrorCode::MAPPING_FILE_NOT_FOUND), filepath);
    }

    m_mappings.clear();

    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;

        size_t sep = line.find("->");
        if (sep == std::string::npos) continue;

        std::string source = line.substr(0, sep);
        std::string target = line.substr(sep + 2);

        source.erase(0, source.find_first_not_of(" \t"));
        source.erase(source.find_last_not_of(" \t") + 1);
        target.erase(0, target.find_first_not_of(" \t"));
        target.erase(target.find_last_not_of(" \t") + 1);

        if (source.empty() || target.empty()) continue;

        BoneMapping mapping;
        mapping.source = source;
        mapping.target = target;
        mapping.isIgnored = (target == "_IGNORE_");
        m_mappings.push_back(mapping);
    }

    file.close();
    Logger::Instance().Info("Loaded " + std::to_string(m_mappings.size()) + " bone mappings from: " + filepath);
    return ConversionError();
}

Skeleton2DData Retargeter::Retarget(const Skeleton2DData& source, const RetargetConfig& config) {
    Skeleton2DData result;
    result.name = source.name;
    result.duration = source.duration;
    result.startTime = source.startTime;

    std::set<std::string> ignoredSet;
    for (const auto& name : config.ignoredBones) {
        for (const auto& track : source.tracks) {
            if (track.boneName.find(name) != std::string::npos) {
                ignoredSet.insert(track.boneName);
            }
        }
    }
    for (const auto& mapping : config.mappings) {
        if (mapping.isIgnored) {
            ignoredSet.insert(mapping.source);
            // Also add the prefixed version for namespace handling
            ignoredSet.insert("mixamorig:" + mapping.source);
        }
    }

    std::unordered_map<std::string, ParentRemapEntry> parentRemap;

    for (const auto& track : source.tracks) {
        if (ignoredSet.count(track.boneName)) {
            Logger::Instance().Debug("Ignoring bone: " + track.boneName);
            continue;
        }

        std::string newName = RemapBoneName(track.boneName, config);
        if (newName.empty() || newName == "_IGNORE_") continue;

        std::string newParent;
        std::string ancestorOriginal = track.parentName;
        if (!track.parentName.empty()) {
            std::string ancestor = track.parentName;
            while (!ancestor.empty() && ignoredSet.count(ancestor)) {
                auto it = std::find_if(source.tracks.begin(), source.tracks.end(),
                    [&ancestor](const Bone2DTrack& t) { return t.boneName == ancestor; });
                if (it != source.tracks.end()) {
                    ancestor = it->parentName;
                } else {
                    ancestor = "";
                }
            }
            ancestorOriginal = ancestor;
            newParent = RemapBoneName(ancestor, config);
        }

        Bone2DTrack newTrack;
        newTrack.boneName = newName;
        newTrack.parentName = newParent;
        newTrack.keyframes = track.keyframes;

        // Log remapping for key bones
        if (newName != track.boneName || newParent != track.parentName) {
            Logger::Instance().Info("Retarget: '" + track.boneName + "' -> '" + newName +
                "' parent '" + track.parentName + "' -> '" + newParent + "'");
        }

        if (newParent != RemapBoneName(track.parentName, config)) {
            ParentRemapEntry entry;
            entry.boneOriginalName = track.boneName;
            entry.newParentOriginalName = ancestorOriginal;
            parentRemap[newName] = entry;
        }

        result.tracks.push_back(newTrack);
    }

    if (!parentRemap.empty()) {
        RecalculateLocalTransforms(result, source, parentRemap, ignoredSet);
    }

    Logger::Instance().Info("Retargeted: " + std::to_string(result.tracks.size()) + " bones");
    return result;
}

void Retargeter::RecalculateLocalTransforms(Skeleton2DData& skeleton, const Skeleton2DData& original,
                                             const std::unordered_map<std::string, ParentRemapEntry>& parentRemap,
                                             const std::set<std::string>& ignoredSet) {
    std::unordered_map<std::string, Transform2D> globalCache;

    std::function<Transform2D(const std::string&, size_t)> computeGlobal =
        [&](const std::string& boneName, size_t frameIdx) -> Transform2D {
        std::string cacheKey = boneName + "_" + std::to_string(frameIdx);
        auto it = globalCache.find(cacheKey);
        if (it != globalCache.end()) return it->second;

        auto trackIt = std::find_if(original.tracks.begin(), original.tracks.end(),
            [&boneName](const Bone2DTrack& t) { return t.boneName == boneName; });
        if (trackIt == original.tracks.end()) return Transform2D();

        Transform2D local;
        if (frameIdx < trackIt->keyframes.size()) {
            local = trackIt->keyframes[frameIdx].transform;
        } else if (!trackIt->keyframes.empty()) {
            local = trackIt->keyframes.back().transform;
        }

        if (trackIt->parentName.empty()) {
            globalCache[cacheKey] = local;
            return local;
        }

        Transform2D parentGlobal = computeGlobal(trackIt->parentName, frameIdx);

        float parentRotRad = MathUtils::DegToRad(parentGlobal.rotation);
        float cosR = std::cos(parentRotRad);
        float sinR = std::sin(parentRotRad);

        Transform2D global;
        float parentActualScaleX = parentGlobal.scaleX;
        float parentActualScaleY = parentGlobal.scaleY;
        if (std::abs(parentActualScaleX) < 0.0001f) parentActualScaleX = 0.0001f;
        if (std::abs(parentActualScaleY) < 0.0001f) parentActualScaleY = 0.0001f;
        global.x = parentGlobal.x + (local.x * cosR - local.y * sinR) * parentActualScaleX;
        global.y = parentGlobal.y + (local.x * sinR + local.y * cosR) * parentActualScaleY;
        global.rotation = MathUtils::NormalizeAngle(parentGlobal.rotation + local.rotation);

        float childActualScaleX = parentActualScaleX * local.scaleX;
        float childActualScaleY = parentActualScaleY * local.scaleY;
        global.scaleX = childActualScaleX;
        global.scaleY = childActualScaleY;

        globalCache[cacheKey] = global;
        return global;
    };

    for (auto& track : skeleton.tracks) {
        auto remapIt = parentRemap.find(track.boneName);
        if (remapIt == parentRemap.end()) continue;

        std::string newParentName = track.parentName;
        if (newParentName.empty()) continue;

        const auto& remapEntry = remapIt->second;

        for (size_t fi = 0; fi < track.keyframes.size(); ++fi) {
            Transform2D childGlobal = computeGlobal(remapEntry.boneOriginalName, fi);

            Transform2D parentGlobal = computeGlobal(remapEntry.newParentOriginalName, fi);

            float parentRotRad = MathUtils::DegToRad(parentGlobal.rotation);
            float cosR = std::cos(parentRotRad);
            float sinR = std::sin(parentRotRad);

            float pScaleX = parentGlobal.scaleX;
            float pScaleY = parentGlobal.scaleY;
            if (std::abs(pScaleX) < 0.0001f) pScaleX = 0.0001f;
            if (std::abs(pScaleY) < 0.0001f) pScaleY = 0.0001f;

            float dx = childGlobal.x - parentGlobal.x;
            float dy = childGlobal.y - parentGlobal.y;

            Transform2D newLocal;
            newLocal.x = (dx * cosR + dy * sinR) / pScaleX;
            newLocal.y = (-dx * sinR + dy * cosR) / pScaleY;
            newLocal.rotation = MathUtils::NormalizeAngle(childGlobal.rotation - parentGlobal.rotation);

            float cScaleX = childGlobal.scaleX;
            float cScaleY = childGlobal.scaleY;
            newLocal.scaleX = cScaleX / pScaleX;
            newLocal.scaleY = cScaleY / pScaleY;

            track.keyframes[fi].transform = newLocal;
        }
    }
}

std::string Retargeter::RemapBoneName(const std::string& sourceName, const RetargetConfig& config) {
    for (const auto& mapping : config.mappings) {
        // Exact match first
        if (mapping.source == sourceName) {
            return mapping.target;
        }
        // Substring match: handle namespace prefixes like "mixamorig:", "CC_Base_", etc.
        // e.g. mapping source "Hips" matches "mixamorig:Hips"
        size_t colonPos = sourceName.find(':');
        if (colonPos != std::string::npos) {
            std::string stripped = sourceName.substr(colonPos + 1);
            if (mapping.source == stripped) {
                return mapping.target;
            }
        }
    }
    return sourceName;
}

bool Retargeter::IsIgnored(const std::string& boneName, const std::vector<std::string>& ignored) {
    for (const auto& name : ignored) {
        if (boneName.find(name) != std::string::npos) {
            return true;
        }
    }
    return false;
}

std::string Retargeter::FindParentInNewSkeleton(const std::string& originalParent, const RetargetConfig& config) {
    return RemapBoneName(originalParent, config);
}
