#pragma once

#include "AnimationData.h"
#include "ErrorCode.h"
#include <string>
#include <vector>
#include <unordered_map>
#include <fstream>

namespace fbxsdk {
    class FbxNode;
    class FbxSurfaceMaterial;
    class FbxProperty;
}

struct TextureInfo {
    std::string name;
    std::string originalPath;
    std::vector<unsigned char> imageData;
    int width = 0;
    int height = 0;
    int channels = 4;
};

struct MeshRenderSettings {
    int width = 512;
    int height = 512;
    int backgroundColor[4] = {0, 0, 0, 0};
    float scale = 1.0f;
    bool bakeAnimation = false;
    int frameCount = 1;
    int fps = 30;
};

struct SpriteFrame {
    std::string name;
    int x = 0, y = 0;
    int width = 0, height = 0;
    float pivotX = 0.5f, pivotY = 0.5f;
};

class ImageExporter {
public:
    ConversionError ExtractTextures(const std::string& fbxPath, const std::string& outputDir);
    ConversionError RenderMeshToImage(const std::string& fbxPath, const std::string& outputPath,
                                     const MeshRenderSettings& settings);
    ConversionError GenerateSpriteSheet(const std::vector<TextureInfo>& textures,
                                       const std::string& outputPath,
                                       int spriteWidth, int spriteHeight);
    const std::vector<TextureInfo>& GetExtractedTextures() const { return m_textures; }

private:
    std::vector<TextureInfo> m_textures;
    std::vector<SpriteFrame> m_sprites;

    void ExtractTexturesRecursive(fbxsdk::FbxNode* node, const std::string& outputDir);
    void ExtractMaterialTextures(fbxsdk::FbxSurfaceMaterial* material, const std::string& outputDir);
    void ExtractTextureFromProperty(fbxsdk::FbxProperty& property, const std::string& outputDir, const std::string& type);
    void WriteTGAFile(std::ofstream& file, const std::vector<unsigned char>& data, int width, int height);
};
