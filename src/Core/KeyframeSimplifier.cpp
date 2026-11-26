#include "KeyframeSimplifier.h"
#include "MathUtils.h"
#include "Logger.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <unordered_map>
#include <map>

Skeleton2DData KeyframeSimplifier::Simplify(const Skeleton2DData& skeleton, const SimplifyConfig& config) {
    Skeleton2DData result;
    result.name = skeleton.name;
    result.duration = skeleton.duration;
    result.startTime = skeleton.startTime;

    for (const auto& track : skeleton.tracks) {
        if (track.keyframes.empty()) continue;

        if (IsConstantTrack(track.keyframes)) {
            Bone2DTrack constTrack = track;
            if (constTrack.keyframes.size() > 2) {
                constTrack.keyframes.erase(constTrack.keyframes.begin() + 1, constTrack.keyframes.end() - 1);
            }
            result.tracks.push_back(constTrack);
            continue;
        }

        auto posKfs = SimplifyPositionTrack(track.keyframes, config.positionEpsilon);
        auto rotKfs = SimplifyRotationTrack(track.keyframes, config.rotationEpsilon);
        auto scaleKfs = SimplifyScaleTrack(track.keyframes, config.scaleEpsilon);

        if (track.boneName == "Hips") {
            Logger::Instance().Info("SimplifyDebug Hips: posKfs=" + std::to_string(posKfs.size()) +
                " rotKfs=" + std::to_string(rotKfs.size()) +
                " scaleKfs=" + std::to_string(scaleKfs.size()));
            if (!posKfs.empty()) {
                Logger::Instance().Info("  posKfs[0]: x=" + std::to_string(posKfs[0].transform.x) +
                    " y=" + std::to_string(posKfs[0].transform.y));
            }
            if (!track.keyframes.empty()) {
                Logger::Instance().Info("  original[0]: x=" + std::to_string(track.keyframes[0].transform.x) +
                    " y=" + std::to_string(track.keyframes[0].transform.y));
            }
        }

        std::set<float> allTimes;
        for (const auto& kf : posKfs) allTimes.insert(kf.time);
        for (const auto& kf : rotKfs) allTimes.insert(kf.time);
        for (const auto& kf : scaleKfs) allTimes.insert(kf.time);

        std::map<float, Transform2D> posMap, rotMap, scaleMap;
        for (const auto& kf : posKfs) posMap[kf.time] = kf.transform;
        for (const auto& kf : rotKfs) rotMap[kf.time] = kf.transform;
        for (const auto& kf : scaleKfs) scaleMap[kf.time] = kf.transform;

        Bone2DTrack newTrack;
        newTrack.boneName = track.boneName;
        newTrack.parentName = track.parentName;

        for (auto time : allTimes) {
            Bone2DKeyframe kf;
            kf.time = time;

            if (posMap.find(time) != posMap.end()) {
                kf.transform.x = posMap[time].x;
                kf.transform.y = posMap[time].y;
            } else if (!posMap.empty()) {
                auto upper = posMap.lower_bound(time);
                if (upper == posMap.begin()) {
                    kf.transform.x = upper->second.x;
                    kf.transform.y = upper->second.y;
                } else if (upper == posMap.end()) {
                    auto last = posMap.rbegin();
                    kf.transform.x = last->second.x;
                    kf.transform.y = last->second.y;
                } else {
                    auto lower = std::prev(upper);
                    float t = (time - lower->first) / (upper->first - lower->first);
                    kf.transform.x = lower->second.x + t * (upper->second.x - lower->second.x);
                    kf.transform.y = lower->second.y + t * (upper->second.y - lower->second.y);
                }
            }

            if (rotMap.find(time) != rotMap.end()) {
                kf.transform.rotation = rotMap[time].rotation;
            } else if (!rotMap.empty()) {
                auto upper = rotMap.lower_bound(time);
                if (upper == rotMap.begin()) {
                    kf.transform.rotation = upper->second.rotation;
                } else if (upper == rotMap.end()) {
                    auto last = rotMap.rbegin();
                    kf.transform.rotation = last->second.rotation;
                } else {
                    auto lower = std::prev(upper);
                    float t = (time - lower->first) / (upper->first - lower->first);
                    float diff = MathUtils::NormalizeAngle(upper->second.rotation - lower->second.rotation);
                    kf.transform.rotation = MathUtils::NormalizeAngle(lower->second.rotation + t * diff);
                }
            }

            if (scaleMap.find(time) != scaleMap.end()) {
                kf.transform.scaleX = scaleMap[time].scaleX;
                kf.transform.scaleY = scaleMap[time].scaleY;
            } else if (!scaleMap.empty()) {
                auto upper = scaleMap.lower_bound(time);
                if (upper == scaleMap.begin()) {
                    kf.transform.scaleX = upper->second.scaleX;
                    kf.transform.scaleY = upper->second.scaleY;
                } else if (upper == scaleMap.end()) {
                    auto last = scaleMap.rbegin();
                    kf.transform.scaleX = last->second.scaleX;
                    kf.transform.scaleY = last->second.scaleY;
                } else {
                    auto lower = std::prev(upper);
                    float t = (time - lower->first) / (upper->first - lower->first);
                    kf.transform.scaleX = lower->second.scaleX + t * (upper->second.scaleX - lower->second.scaleX);
                    kf.transform.scaleY = lower->second.scaleY + t * (upper->second.scaleY - lower->second.scaleY);
                }
            }

            newTrack.keyframes.push_back(kf);
        }

        result.tracks.push_back(newTrack);
    }

    int originalCount = 0, simplifiedCount = 0;
    for (const auto& t : skeleton.tracks) originalCount += static_cast<int>(t.keyframes.size());
    for (const auto& t : result.tracks) simplifiedCount += static_cast<int>(t.keyframes.size());

    Logger::Instance().Info("Simplified: " + std::to_string(originalCount) + " -> " +
                            std::to_string(simplifiedCount) + " keyframes (" +
                            std::to_string(skeleton.tracks.size()) + " bones)");

    return result;
}

bool KeyframeSimplifier::IsConstantTrack(const std::vector<Bone2DKeyframe>& keyframes) {
    if (keyframes.size() < 3) return false;
    const auto& first = keyframes[0].transform;
    for (size_t i = 1; i < keyframes.size(); ++i) {
        const auto& kf = keyframes[i].transform;
        if (std::abs(kf.x - first.x) > 0.0001f ||
            std::abs(kf.y - first.y) > 0.0001f ||
            std::abs(kf.rotation - first.rotation) > 0.0001f ||
            std::abs(kf.scaleX - first.scaleX) > 0.0001f ||
            std::abs(kf.scaleY - first.scaleY) > 0.0001f) {
            return false;
        }
    }
    return true;
}

std::vector<Bone2DKeyframe> KeyframeSimplifier::SimplifyPositionTrack(const std::vector<Bone2DKeyframe>& keyframes, float epsilon) {
    if (keyframes.size() < 3) return keyframes;

    std::vector<float> times(keyframes.size());
    std::vector<float> xValues(keyframes.size()), yValues(keyframes.size());
    for (size_t i = 0; i < keyframes.size(); ++i) {
        xValues[i] = keyframes[i].transform.x;
        yValues[i] = keyframes[i].transform.y;
        times[i] = keyframes[i].time;
    }

    auto xSimplified = DouglasPeucker(xValues, times, epsilon);
    auto ySimplified = DouglasPeucker(yValues, times, epsilon);

    if (!keyframes.empty() && std::abs(keyframes[0].transform.y) > 1.0f) {
        Logger::Instance().Info("SimplifyPosDebug: input[0] y=" + std::to_string(keyframes[0].transform.y) +
            " xSimp=" + std::to_string(xSimplified.size()) +
            " ySimp=" + std::to_string(ySimplified.size()));
        if (!ySimplified.empty()) {
            Logger::Instance().Info("  ySimp[0]: time=" + std::to_string(ySimplified[0].time) +
                " transform.x=" + std::to_string(ySimplified[0].transform.x));
        }
    }

    std::set<float> keyTimes;
    for (const auto& kf : xSimplified) keyTimes.insert(kf.time);
    for (const auto& kf : ySimplified) keyTimes.insert(kf.time);

    std::map<float, float> xMap, yMap;
    for (const auto& kf : xSimplified) xMap[kf.time] = kf.transform.x;
    for (const auto& kf : ySimplified) yMap[kf.time] = kf.transform.x;

    if (!yMap.empty()) {
        Logger::Instance().Info("  yMap first: time=" + std::to_string(yMap.begin()->first) +
            " val=" + std::to_string(yMap.begin()->second));
    }

    std::vector<Bone2DKeyframe> result;
    for (auto time : keyTimes) {
        Bone2DKeyframe kf;
        kf.time = time;

        if (xMap.find(time) != xMap.end()) {
            kf.transform.x = xMap[time];
        } else if (!xMap.empty()) {
            auto upper = xMap.lower_bound(time);
            if (upper == xMap.begin()) {
                kf.transform.x = upper->second;
            } else if (upper == xMap.end()) {
                kf.transform.x = xMap.rbegin()->second;
            } else {
                auto lower = std::prev(upper);
                float t = (time - lower->first) / (upper->first - lower->first);
                kf.transform.x = lower->second + t * (upper->second - lower->second);
            }
        }

        if (yMap.find(time) != yMap.end()) {
            kf.transform.y = yMap[time];
        } else if (!yMap.empty()) {
            auto upper = yMap.lower_bound(time);
            if (upper == yMap.begin()) {
                kf.transform.y = upper->second;
            } else if (upper == yMap.end()) {
                kf.transform.y = yMap.rbegin()->second;
            } else {
                auto lower = std::prev(upper);
                float t = (time - lower->first) / (upper->first - lower->first);
                kf.transform.y = lower->second + t * (upper->second - lower->second);
            }
        }

        result.push_back(kf);
    }

    if (!result.empty() && std::abs(keyframes[0].transform.y) > 1.0f) {
        Logger::Instance().Info("  result[0]: x=" + std::to_string(result[0].transform.x) +
            " y=" + std::to_string(result[0].transform.y));
    }

    return result;
}

std::vector<Bone2DKeyframe> KeyframeSimplifier::SimplifyRotationTrack(const std::vector<Bone2DKeyframe>& keyframes, float epsilon) {
    if (keyframes.size() < 2) return keyframes;

    std::vector<Bone2DKeyframe> unwrapped = keyframes;
    for (size_t i = 1; i < unwrapped.size(); ++i) {
        float prev = unwrapped[i - 1].transform.rotation;
        float curr = unwrapped[i].transform.rotation;
        float diff = curr - prev;
        if (diff > 180.0f) diff -= 360.0f;
        else if (diff < -180.0f) diff += 360.0f;
        unwrapped[i].transform.rotation = unwrapped[i - 1].transform.rotation + diff;
    }

    std::vector<float> values(unwrapped.size());
    std::vector<float> times(unwrapped.size());
    for (size_t i = 0; i < unwrapped.size(); ++i) {
        values[i] = unwrapped[i].transform.rotation;
        times[i] = unwrapped[i].time;
    }

    auto simplified = DouglasPeucker(values, times, epsilon);

    std::vector<Bone2DKeyframe> result;
    for (const auto& kf : simplified) {
        Bone2DKeyframe newKf;
        newKf.time = kf.time;
        newKf.transform.rotation = kf.transform.x;
        result.push_back(newKf);
    }

    return result;
}

std::vector<Bone2DKeyframe> KeyframeSimplifier::SimplifyScaleTrack(const std::vector<Bone2DKeyframe>& keyframes, float epsilon) {
    if (keyframes.size() < 3) return keyframes;

    std::vector<float> times(keyframes.size());
    std::vector<float> sxValues(keyframes.size()), syValues(keyframes.size());
    for (size_t i = 0; i < keyframes.size(); ++i) {
        sxValues[i] = keyframes[i].transform.scaleX;
        syValues[i] = keyframes[i].transform.scaleY;
        times[i] = keyframes[i].time;
    }

    auto sxSimplified = DouglasPeucker(sxValues, times, epsilon);
    auto sySimplified = DouglasPeucker(syValues, times, epsilon);

    std::set<float> keyTimes;
    for (const auto& kf : sxSimplified) keyTimes.insert(kf.time);
    for (const auto& kf : sySimplified) keyTimes.insert(kf.time);

    std::map<float, float> sxMap, syMap;
    for (const auto& kf : sxSimplified) sxMap[kf.time] = kf.transform.x;
    for (const auto& kf : sySimplified) syMap[kf.time] = kf.transform.x;

    std::vector<Bone2DKeyframe> result;
    for (auto time : keyTimes) {
        Bone2DKeyframe kf;
        kf.time = time;

        if (sxMap.find(time) != sxMap.end()) {
            kf.transform.scaleX = sxMap[time];
        } else if (!sxMap.empty()) {
            auto upper = sxMap.lower_bound(time);
            if (upper == sxMap.begin()) {
                kf.transform.scaleX = upper->second;
            } else if (upper == sxMap.end()) {
                kf.transform.scaleX = sxMap.rbegin()->second;
            } else {
                auto lower = std::prev(upper);
                float t = (time - lower->first) / (upper->first - lower->first);
                kf.transform.scaleX = lower->second + t * (upper->second - lower->second);
            }
        }

        if (syMap.find(time) != syMap.end()) {
            kf.transform.scaleY = syMap[time];
        } else if (!syMap.empty()) {
            auto upper = syMap.lower_bound(time);
            if (upper == syMap.begin()) {
                kf.transform.scaleY = upper->second;
            } else if (upper == syMap.end()) {
                kf.transform.scaleY = syMap.rbegin()->second;
            } else {
                auto lower = std::prev(upper);
                float t = (time - lower->first) / (upper->first - lower->first);
                kf.transform.scaleY = lower->second + t * (upper->second - lower->second);
            }
        }

        result.push_back(kf);
    }

    return result;
}

std::vector<Bone2DKeyframe> KeyframeSimplifier::DouglasPeucker(const std::vector<float>& values,
                                                                const std::vector<float>& times,
                                                                float epsilon) {
    if (values.size() < 3) {
        std::vector<Bone2DKeyframe> result;
        for (size_t i = 0; i < values.size(); ++i) {
            Bone2DKeyframe kf;
            kf.time = times[i];
            kf.transform.x = values[i];
            result.push_back(kf);
        }
        return result;
    }

    float maxDist = 0.0f;
    size_t maxIdx = 0;
    float startVal = values.front();
    float endVal = values.back();
    float timeRange = times.back() - times.front();

    for (size_t i = 1; i + 1 < values.size(); ++i) {
        float dist;
        if (std::abs(timeRange) < 0.000001f) {
            dist = std::abs(values[i] - startVal);
        } else {
            dist = std::abs(values[i] - (startVal + (endVal - startVal) *
                              (times[i] - times.front()) / timeRange));
        }
        if (dist > maxDist) {
            maxDist = dist;
            maxIdx = i;
        }
    }

    if (maxDist > epsilon && maxIdx > 0 && maxIdx < values.size() - 1) {
        auto left = DouglasPeucker(
            std::vector<float>(values.begin(), values.begin() + maxIdx + 1),
            std::vector<float>(times.begin(), times.begin() + maxIdx + 1),
            epsilon);
        auto right = DouglasPeucker(
            std::vector<float>(values.begin() + maxIdx, values.end()),
            std::vector<float>(times.begin() + maxIdx, times.end()),
            epsilon);

        std::vector<Bone2DKeyframe> result;
        result.insert(result.end(), left.begin(), left.end() - 1);
        result.insert(result.end(), right.begin(), right.end());
        return result;
    }

    std::vector<Bone2DKeyframe> result;
    Bone2DKeyframe first, last;
    first.time = times.front();
    first.transform.x = values.front();
    last.time = times.back();
    last.transform.x = values.back();
    result.push_back(first);
    result.push_back(last);
    return result;
}
