#include "SpineExporter.h"
#include "MathUtils.h"
#include "ErrorCode.h"
#include "Logger.h"
#include "UnicodePath.h"
#include <fstream>
#include <iomanip>
#include <sstream>
#include <cmath>
#include <unordered_map>
#include <algorithm>

ConversionError SpineExporter::Export(const SpineSkeletonData& skeleton, const std::string& outputPath, const ExportConfig& config) {
    auto file = UnicodePath::OpenOfstream(outputPath);
    if (!file.is_open()) {
        return ConversionError(ErrorCode::JSON_WRITE_FAILED,
            ErrorCodeToString(ErrorCode::JSON_WRITE_FAILED), outputPath);
    }

    std::string json = BuildSkeletonJSON(skeleton, config);
    file << json;
    file.close();

    Logger::Instance().Info("Exported Spine JSON to: " + outputPath);
    return ConversionError();
}

void SpineExporter::SetSlots(const std::vector<SpineSlot>& slots) {
    m_slots = slots;
}

void SpineExporter::SetSkins(const std::vector<SpineSkin>& skins) {
    m_skins = skins;
}

void SpineExporter::SetFPS(float fps) {
    m_fps = fps;
}

std::string SpineExporter::BuildSkeletonJSON(const SpineSkeletonData& skeleton, const ExportConfig& config) {
    std::ostringstream oss;

    oss << "{\n";
    oss << Indent(1) << "\"skeleton\": {\n";
    oss << Indent(2) << "\"hash\": \"\",\n";
    oss << Indent(2) << "\"spine\": \"" << skeleton.spineVersion << "\",\n";
    oss << Indent(2) << "\"x\": 0,\n";
    oss << Indent(2) << "\"y\": 0,\n";
    oss << Indent(2) << "\"width\": " << FormatFloat(skeleton.width, config.positionPrecision) << ",\n";
    oss << Indent(2) << "\"height\": " << FormatFloat(skeleton.height, config.positionPrecision) << ",\n";
    oss << Indent(2) << "\"fps\": " << FormatFloat(m_fps, 1);
    oss << "\n" << Indent(1) << "},\n";

    oss << BuildBonesJSON(skeleton, config);

    if (!m_slots.empty()) {
        oss << BuildSlotsJSON(config);
    }

    if (!m_skins.empty()) {
        oss << BuildSkinsJSON(skeleton, config);
    }

    oss << BuildAnimationsJSON(skeleton, config);

    oss << "}\n";
    return oss.str();
}

std::string SpineExporter::BuildBonesJSON(const SpineSkeletonData& skeleton, const ExportConfig& config) {
    std::ostringstream oss;

    oss << Indent(1) << "\"bones\": [\n";
    for (size_t i = 0; i < skeleton.bones.size(); ++i) {
        const auto& bone = skeleton.bones[i];
        oss << Indent(2) << "{\n";
        oss << Indent(3) << "\"name\": \"" << EscapeJSON(bone.name) << "\"";
        if (!bone.parent.empty()) {
            oss << ",\n" << Indent(3) << "\"parent\": \"" << EscapeJSON(bone.parent) << "\"";
        }
        if (std::abs(bone.x) > 0.0001f) {
            oss << ",\n" << Indent(3) << "\"x\": " << FormatFloat(bone.x, config.positionPrecision);
        }
        if (std::abs(bone.y) > 0.0001f) {
            oss << ",\n" << Indent(3) << "\"y\": " << FormatFloat(bone.y, config.positionPrecision);
        }
        if (std::abs(bone.rotation) > 0.0001f) {
            oss << ",\n" << Indent(3) << "\"rotation\": " << FormatFloat(bone.rotation, config.rotationPrecision);
        }
        if (std::abs(bone.scaleX - 1.0f) > 0.0001f) {
            oss << ",\n" << Indent(3) << "\"scaleX\": " << FormatFloat(bone.scaleX, config.scalePrecision);
        }
        if (std::abs(bone.scaleY - 1.0f) > 0.0001f) {
            oss << ",\n" << Indent(3) << "\"scaleY\": " << FormatFloat(bone.scaleY, config.scalePrecision);
        }
        oss << "\n" << Indent(2) << "}";
        if (i < skeleton.bones.size() - 1) oss << ",";
        oss << "\n";
    }
    oss << Indent(1) << "],\n";

    return oss.str();
}

std::string SpineExporter::BuildSlotsJSON(const ExportConfig& config) {
    std::ostringstream oss;

    oss << Indent(1) << "\"slots\": [\n";
    for (size_t i = 0; i < m_slots.size(); ++i) {
        const auto& slot = m_slots[i];
        oss << Indent(2) << "{\n";
        oss << Indent(3) << "\"name\": \"" << EscapeJSON(slot.name) << "\",\n";
        oss << Indent(3) << "\"bone\": \"" << EscapeJSON(slot.bone) << "\"";
        if (!slot.attachment.empty()) {
            oss << ",\n" << Indent(3) << "\"attachment\": \"" << EscapeJSON(slot.attachment) << "\"";
        }
        if (!slot.color.empty()) {
            oss << ",\n" << Indent(3) << "\"color\": \"" << slot.color << "\"";
        }
        oss << "\n" << Indent(2) << "}";
        if (i < m_slots.size() - 1) oss << ",";
        oss << "\n";
    }
    oss << Indent(1) << "],\n";

    return oss.str();
}

std::string SpineExporter::BuildSkinsJSON(const SpineSkeletonData& skeleton, const ExportConfig& config) {
    std::ostringstream oss;

    std::unordered_map<std::string, int> boneIndexMap;
    for (size_t i = 0; i < skeleton.bones.size(); ++i) {
        boneIndexMap[skeleton.bones[i].name] = static_cast<int>(i);
    }

    oss << Indent(1) << "\"skins\": [\n";
    for (size_t si = 0; si < m_skins.size(); ++si) {
        const auto& skin = m_skins[si];
        oss << Indent(2) << "{\n";
        oss << Indent(3) << "\"name\": \"" << EscapeJSON(skin.name) << "\",\n";
        oss << Indent(3) << "\"attachments\": {\n";

        std::unordered_map<std::string, std::vector<size_t>> slotAttachments;
        for (size_t ai = 0; ai < skin.attachments.size(); ++ai) {
            slotAttachments[skin.attachments[ai].first].push_back(ai);
        }

        size_t slotIdx = 0;
        for (const auto& [slotName, indices] : slotAttachments) {
            oss << Indent(4) << "\"" << EscapeJSON(slotName) << "\": {\n";
            for (size_t j = 0; j < indices.size(); ++j) {
                const auto& att = skin.attachments[indices[j]].second;

                if (att.type == "mesh" && !att.uvs.empty() && !att.triangles.empty() && !att.vertices.empty()) {
                    if (!att.linkedMeshParent.empty()) {
                        // Linked mesh: shares parent's vertices/UVs/weights and (via
                        // "timelines": true) the parent's deform timeline, so segment
                        // attachments don't duplicate deform data. The per-segment
                        // triangle order is emitted as a custom "triangles" field;
                        // standard runtimes ignore it (they inherit the parent's
                        // order), while our viewer restores it after loading.
                        oss << Indent(5) << "\"" << EscapeJSON(att.name) << "\": {\n";
                        oss << Indent(6) << "\"type\": \"linkedmesh\",\n";
                        oss << Indent(6) << "\"parent\": \"" << EscapeJSON(att.linkedMeshParent) << "\",\n";
                        if (!att.path.empty()) {
                            oss << Indent(6) << "\"path\": \"" << EscapeJSON(att.path) << "\",\n";
                        }
                        oss << Indent(6) << "\"timelines\": true,\n";
                        oss << Indent(6) << "\"triangles\": [";
                        for (size_t ti = 0; ti < att.triangles.size(); ++ti) {
                            if (ti > 0) oss << ", ";
                            oss << att.triangles[ti];
                        }
                        oss << "]\n";
                        oss << Indent(5) << "}";
                        if (j < indices.size() - 1) oss << ",";
                        oss << "\n";
                        continue;
                    }
                    oss << Indent(5) << "\"" << EscapeJSON(att.name) << "\": {\n";
                    oss << Indent(6) << "\"type\": \"mesh\",\n";

                    if (!att.path.empty()) {
                        oss << Indent(6) << "\"path\": \"" << EscapeJSON(att.path) << "\",\n";
                    }

                    oss << Indent(6) << "\"uvs\": [";
                    for (size_t ui = 0; ui < att.uvs.size(); ++ui) {
                        if (ui > 0) oss << ", ";
                        float uvVal = att.uvs[ui];
                        if (ui % 2 == 1) uvVal = 1.0f - uvVal;
                        oss << FormatFloat(uvVal, 4);
                    }
                    oss << "],\n";

                    oss << Indent(6) << "\"triangles\": [";
                    for (size_t ti = 0; ti < att.triangles.size(); ++ti) {
                        if (ti > 0) oss << ", ";
                        oss << att.triangles[ti];
                    }
                    oss << "],\n";

                    // Custom field: front-facing-only render list for this
                    // segment's s0 mesh. Standard runtimes ignore it (they use
                    // "triangles" above); our viewer applies it after load so
                    // back faces never paint over later slots' front faces.
                    if (!att.renderTriangles.empty()) {
                        oss << Indent(6) << "\"renderTriangles\": [";
                        for (size_t ti = 0; ti < att.renderTriangles.size(); ++ti) {
                            if (ti > 0) oss << ", ";
                            oss << att.renderTriangles[ti];
                        }
                        oss << "],\n";
                    }

                    oss << Indent(6) << "\"vertices\": [";
                    for (size_t vi = 0; vi < att.vertices.size(); ++vi) {
                        if (vi > 0) oss << ", ";
                        const auto& vertex = att.vertices[vi];
                        int boneCount = static_cast<int>(vertex.weights.size());
                        if (boneCount == 0) {
                            oss << "1, 0, 0, 0, 1";
                        } else {
                            oss << boneCount;
                            for (const auto& w : vertex.weights) {
                                oss << ", " << w.boneIndex << ", "
                                    << FormatFloat(w.x, config.positionPrecision) << ", "
                                    << FormatFloat(w.y, config.positionPrecision) << ", "
                                    << FormatFloat(w.weight, 3);
                            }
                        }
                    }
                    oss << "],\n";

                    oss << Indent(6) << "\"hull\": " << att.hull << ",\n";
                    oss << Indent(6) << "\"width\": " << FormatFloat(att.width, config.positionPrecision) << ",\n";
                    oss << Indent(6) << "\"height\": " << FormatFloat(att.height, config.positionPrecision) << "\n";

                    oss << Indent(5) << "}";
                } else {
                    oss << Indent(5) << "\"" << EscapeJSON(att.name) << "\": {";
                    bool needComma = false;

                    if (!att.path.empty()) {
                        oss << "\"path\": \"" << EscapeJSON(att.path) << "\"";
                        needComma = true;
                    }

                    if (std::abs(att.x) > 0.0001f) {
                        if (needComma) oss << ", ";
                        oss << "\"x\": " << FormatFloat(att.x, config.positionPrecision);
                        needComma = true;
                    }
                    if (std::abs(att.y) > 0.0001f) {
                        if (needComma) oss << ", ";
                        oss << "\"y\": " << FormatFloat(att.y, config.positionPrecision);
                        needComma = true;
                    }
                    if (std::abs(att.rotation) > 0.0001f) {
                        if (needComma) oss << ", ";
                        oss << "\"rotation\": " << FormatFloat(att.rotation, config.rotationPrecision);
                        needComma = true;
                    }
                    if (att.width > 0.0001f) {
                        if (needComma) oss << ", ";
                        oss << "\"width\": " << FormatFloat(att.width, config.positionPrecision);
                        needComma = true;
                    }
                    if (att.height > 0.0001f) {
                        if (needComma) oss << ", ";
                        oss << "\"height\": " << FormatFloat(att.height, config.positionPrecision);
                        needComma = true;
                    }

                    oss << "}";
                }

                if (j < indices.size() - 1) oss << ",";
                oss << "\n";
            }
            oss << Indent(4) << "}";
            if (slotIdx < slotAttachments.size() - 1) oss << ",";
            oss << "\n";
            slotIdx++;
        }

        oss << Indent(3) << "}\n";
        oss << Indent(2) << "}";
        if (si < m_skins.size() - 1) oss << ",";
        oss << "\n";
    }
    oss << Indent(1) << "],\n";

    return oss.str();
}

std::string SpineExporter::BuildAnimationsJSON(const SpineSkeletonData& skeleton, const ExportConfig& config) {
    std::ostringstream oss;

    oss << Indent(1) << "\"animations\": {\n";
    for (size_t ai = 0; ai < skeleton.animations.size(); ++ai) {
        const auto& anim = skeleton.animations[ai];
        oss << Indent(2) << "\"" << EscapeJSON(anim.name) << "\": {\n";

        if (!anim.duration.empty()) {
            oss << Indent(3) << "\"duration\": " << anim.duration;
            if (!anim.bones.empty()) {
                oss << ",";
            }
            oss << "\n";
        }

        if (!anim.bones.empty()) {
            oss << Indent(3) << "\"bones\": {\n";

            for (size_t bi = 0; bi < anim.bones.size(); ++bi) {
                const auto& boneAnim = anim.bones[bi];
                oss << Indent(4) << "\"" << EscapeJSON(boneAnim.name) << "\": {\n";

                int channelCount = (!boneAnim.translate.empty() ? 1 : 0) +
                                   (!boneAnim.rotate.empty() ? 1 : 0) +
                                   (!boneAnim.scale.empty() ? 1 : 0);
                int channelIdx = 0;

                if (!boneAnim.translate.empty()) {
                    oss << Indent(5) << "\"translate\": [\n";
                    for (size_t ki = 0; ki < boneAnim.translate.size(); ++ki) {
                        const auto& kf = boneAnim.translate[ki];
                        oss << Indent(6) << "{ \"time\": " << FormatFloat(kf.time, config.timePrecision)
                            << ", \"x\": " << FormatFloat(kf.x, config.positionPrecision)
                            << ", \"y\": " << FormatFloat(kf.y, config.positionPrecision) << " }";
                        if (ki < boneAnim.translate.size() - 1) oss << ",";
                        oss << "\n";
                    }
                    oss << Indent(5) << "]";
                    channelIdx++;
                    if (channelIdx < channelCount) oss << ",";
                    oss << "\n";
                }

                if (!boneAnim.rotate.empty()) {
                    oss << Indent(5) << "\"rotate\": [\n";
                    for (size_t ki = 0; ki < boneAnim.rotate.size(); ++ki) {
                        const auto& kf = boneAnim.rotate[ki];
                        oss << Indent(6) << "{ \"time\": " << FormatFloat(kf.time, config.timePrecision)
                        << ", \"value\": " << FormatFloat(kf.value, config.rotationPrecision) << " }";
                        if (ki < boneAnim.rotate.size() - 1) oss << ",";
                        oss << "\n";
                    }
                    oss << Indent(5) << "]";
                    channelIdx++;
                    if (channelIdx < channelCount) oss << ",";
                    oss << "\n";
                }

                if (!boneAnim.scale.empty()) {
                    oss << Indent(5) << "\"scale\": [\n";
                    for (size_t ki = 0; ki < boneAnim.scale.size(); ++ki) {
                        const auto& kf = boneAnim.scale[ki];
                        oss << Indent(6) << "{ \"time\": " << FormatFloat(kf.time, config.timePrecision)
                            << ", \"x\": " << FormatFloat(kf.x, config.scalePrecision)
                            << ", \"y\": " << FormatFloat(kf.y, config.scalePrecision) << " }";
                        if (ki < boneAnim.scale.size() - 1) oss << ",";
                        oss << "\n";
                    }
                    oss << Indent(5) << "]\n";
                }

                oss << Indent(4) << "}";
                if (bi < anim.bones.size() - 1) oss << ",";
                oss << "\n";
            }

            oss << Indent(3) << "}\n";
        }

        // Export slot attachment timelines under "slots" > slot > "attachment".
        // This is where the Spine runtime (spine-player 4.x SkeletonJson) reads
        // per-slot attachment switching. NOTE: a previous version wrote these
        // under "attachments" > skin > slot > "attachment", which the runtime
        // silently ignores, so depth-segment switching never took effect.
        if (!anim.attachments.empty()) {
            // Collect slots in insertion order
            std::vector<std::string> attSlotOrder;
            std::unordered_map<std::string, size_t> slotAttachmentIdx;
            for (size_t ai = 0; ai < anim.attachments.size(); ++ai) {
                const auto& sn = anim.attachments[ai].slotName;
                if (slotAttachmentIdx.count(sn) == 0) {
                    attSlotOrder.push_back(sn);
                    slotAttachmentIdx[sn] = ai;
                }
            }
            oss << ",\n" << Indent(3) << "\"slots\": {\n";
            for (size_t sli = 0; sli < attSlotOrder.size(); ++sli) {
                const auto& slotName = attSlotOrder[sli];
                const auto& at = anim.attachments[slotAttachmentIdx[slotName]];
                oss << Indent(4) << "\"" << EscapeJSON(slotName) << "\": {\n";
                oss << Indent(5) << "\"attachment\": [\n";
                for (size_t ki = 0; ki < at.keyframes.size(); ++ki) {
                    const auto& kf = at.keyframes[ki];
                    oss << Indent(6) << "{ \"time\": " << FormatFloat(kf.time, config.timePrecision);
                    oss << ", \"name\": \"" << EscapeJSON(kf.attachmentName) << "\" }";
                    if (ki < at.keyframes.size() - 1) oss << ",";
                    oss << "\n";
                }
                oss << Indent(5) << "]\n";
                oss << Indent(4) << "}";
                if (sli < attSlotOrder.size() - 1) oss << ",";
                oss << "\n";
            }
            oss << Indent(3) << "}";
        }

        // Export deform channels under "attachments" > skin > slot:
        //   skin > slot > attachmentName > "deform" > [keyframes]
        bool hasAttachmentChannels = !anim.deform.empty();
        if (hasAttachmentChannels) {
            // Collect skins in insertion order from deform tracks
            std::vector<std::string> skinOrder;
            auto addSkin = [&](const std::string& sk) {
                if (std::find(skinOrder.begin(), skinOrder.end(), sk) == skinOrder.end()) {
                    skinOrder.push_back(sk);
                }
            };
            for (const auto& dt : anim.deform) addSkin(dt.skinName);

            oss << ",\n" << Indent(3) << "\"attachments\": {\n";
            for (size_t si = 0; si < skinOrder.size(); ++si) {
                const auto& skinName = skinOrder[si];

                // Collect slots in insertion order for this skin
                std::vector<std::string> slotOrder;
                std::unordered_map<std::string, std::vector<size_t>> slotDeform;
                auto addSlot = [&](const std::string& sn) {
                    if (std::find(slotOrder.begin(), slotOrder.end(), sn) == slotOrder.end()) {
                        slotOrder.push_back(sn);
                    }
                };
                for (size_t di = 0; di < anim.deform.size(); ++di) {
                    if (anim.deform[di].skinName != skinName) continue;
                    const auto& sn = anim.deform[di].slotName;
                    addSlot(sn);
                    slotDeform[sn].push_back(di);
                }

                oss << Indent(4) << "\"" << EscapeJSON(skinName) << "\": {\n";
                for (size_t sli = 0; sli < slotOrder.size(); ++sli) {
                    const auto& slotName = slotOrder[sli];
                    oss << Indent(5) << "\"" << EscapeJSON(slotName) << "\": {\n";

                    // Count deform entries for this slot
                    size_t deformCount = slotDeform.count(slotName) ? slotDeform[slotName].size() : 0;
                    size_t totalEntries = deformCount;
                    size_t currentEntry = 0;

                    // Output deform tracks
                    auto sdIt = slotDeform.find(slotName);
                    if (sdIt != slotDeform.end()) {
                        for (size_t di : sdIt->second) {
                            const auto& dt = anim.deform[di];
                            oss << Indent(6) << "\"" << EscapeJSON(dt.attachmentName) << "\": {\n";
                            oss << Indent(7) << "\"deform\": [\n";
                            for (size_t ki = 0; ki < dt.keyframes.size(); ++ki) {
                                const auto& kf = dt.keyframes[ki];
                                // Sparse export: only write the [first,last] non-zero
                                // span with an "offset" prefix; an all-zero keyframe
                                // writes no "vertices" at all (runtime resets deform
                                // to zero, which is exactly the intended value).
                                size_t first = kf.vertices.size(), last = 0;
                                for (size_t vi = 0; vi < kf.vertices.size(); ++vi) {
                                    if (kf.vertices[vi] != 0.0f) {
                                        if (first > vi) first = vi;
                                        last = vi;
                                    }
                                }
                                oss << Indent(8) << "{ \"time\": " << FormatFloat(kf.time, config.timePrecision);
                                if (first <= last) {
                                    if (first > 0) oss << ", \"offset\": " << first;
                                    oss << ", \"vertices\": [";
                                    for (size_t vi = first; vi <= last; ++vi) {
                                        if (vi > first) oss << ", ";
                                        oss << FormatFloat(kf.vertices[vi], config.positionPrecision);
                                    }
                                    oss << "]";
                                }
                                oss << " }";
                                if (ki < dt.keyframes.size() - 1) oss << ",";
                                oss << "\n";
                            }
                            oss << Indent(7) << "]\n";
                            oss << Indent(6) << "}";
                            currentEntry++;
                            if (currentEntry < totalEntries) oss << ",";
                            oss << "\n";
                        }
                    }

                    oss << Indent(5) << "}";
                    if (sli < slotOrder.size() - 1) oss << ",";
                    oss << "\n";
                }
                oss << Indent(4) << "}";
                if (si < skinOrder.size() - 1) oss << ",";
                oss << "\n";
            }
            oss << Indent(3) << "}";
        }

        // Export draw order channel (per-frame slot reordering)
        if (!anim.drawOrder.empty()) {
            oss << ",\n" << Indent(3) << "\"drawOrder\": [\n";
            for (size_t di = 0; di < anim.drawOrder.size(); ++di) {
                const auto& kf = anim.drawOrder[di];
                oss << Indent(4) << "{ \"time\": " << FormatFloat(kf.time, config.timePrecision);
                if (!kf.offsets.empty()) {
                    oss << ", \"offsets\": [";
                    for (size_t oi = 0; oi < kf.offsets.size(); ++oi) {
                        if (oi > 0) oss << ", ";
                        oss << "{\"slot\": \"" << EscapeJSON(kf.offsets[oi].slotName)
                            << "\", \"offset\": " << kf.offsets[oi].offset << "}";
                    }
                    oss << "]";
                }
                oss << " }";
                if (di < anim.drawOrder.size() - 1) oss << ",";
                oss << "\n";
            }
            oss << Indent(3) << "]";
        }

        oss << Indent(2) << "}";
        if (ai < skeleton.animations.size() - 1) oss << ",";
        oss << "\n";
    }
    oss << Indent(1) << "}\n";

    return oss.str();
}

void SpineExporter::BuildSetupPose(const Skeleton2DData& skeleton2D, SpineSkeletonData& outSpine) {
    outSpine.bones.clear();
    for (const auto& track : skeleton2D.tracks) {
        SpineBoneSetup bone;
        bone.name = track.boneName;
        bone.parent = track.parentName;
        if (!track.keyframes.empty()) {
            const auto& firstKf = track.keyframes.front();
            bone.x = firstKf.transform.x;
            bone.y = firstKf.transform.y;
            bone.rotation = firstKf.transform.rotation;
            bone.scaleX = firstKf.transform.scaleX;
            bone.scaleY = firstKf.transform.scaleY;
            Logger::Instance().Info("  SetupPose '" + track.boneName +
                "' x=" + std::to_string(bone.x) + " y=" + std::to_string(bone.y) +
                " rot=" + std::to_string(bone.rotation));
        }
        outSpine.bones.push_back(bone);
    }
}

std::string SpineExporter::Indent(int level) {
    return std::string(level * 2, ' ');
}

std::string SpineExporter::FormatFloat(float value, int precision) {
    if (std::isnan(value) || std::isinf(value)) value = 0.0f;
    if (value == 0.0f) value = 0.0f;
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(precision);
    oss << value;
    std::string str = oss.str();
    size_t dot = str.find('.');
    if (dot != std::string::npos) {
        size_t lastNonZero = str.find_last_not_of('0');
        if (lastNonZero > dot) {
            str = str.substr(0, lastNonZero + 1);
        } else {
            str = str.substr(0, dot);
        }
    }
    return str;
}

std::string SpineExporter::EscapeJSON(const std::string& str) {
    std::string result;
    for (char c : str) {
        if (c == '"') result += "\\\"";
        else if (c == '\\') result += "\\\\";
        else if (c == '\n') result += "\\n";
        else result += c;
    }
    return result;
}
