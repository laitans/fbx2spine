#include "ImageExporter.h"
#include "Logger.h"
#include "ErrorCode.h"
#include "UnicodePath.h"

#include <fbxsdk.h>
#include <cmath>
#include <fstream>

ConversionError ImageExporter::ExtractTextures(const std::string& fbxPath, const std::string& outputDir) {
    m_textures.clear();

    FbxManager* manager = FbxManager::Create();
    if (!manager) {
        return ConversionError(ErrorCode::FBX_SDK_INIT_FAILED,
            ErrorCodeToString(ErrorCode::FBX_SDK_INIT_FAILED), "Failed to create FbxManager");
    }

    FbxIOSettings* ios = FbxIOSettings::Create(manager, IOSROOT);
    manager->SetIOSettings(ios);

    FbxImporter* importer = FbxImporter::Create(manager, "");
    std::string safeFbxPath = UnicodePath::GetFBXSafePath(fbxPath);
    if (!importer->Initialize(safeFbxPath.c_str(), -1, ios)) {
        return ConversionError(ErrorCode::FBX_LOAD_FAILED,
            ErrorCodeToString(ErrorCode::FBX_LOAD_FAILED),
            importer->GetStatus().GetErrorString());
    }

    FbxScene* scene = FbxScene::Create(manager, "");
    if (!importer->Import(scene)) {
        UnicodePath::CleanupTempFBX(safeFbxPath);
        return ConversionError(ErrorCode::FBX_LOAD_FAILED,
            ErrorCodeToString(ErrorCode::FBX_LOAD_FAILED), "Failed to import scene");
    }
    UnicodePath::CleanupTempFBX(safeFbxPath);

    FbxNode* rootNode = scene->GetRootNode();
    if (rootNode) {
        for (int i = 0; i < rootNode->GetChildCount(); ++i) {
            FbxNode* childNode = rootNode->GetChild(i);
            ExtractTexturesRecursive(childNode, outputDir);
        }
    }

    importer->Destroy();
    scene->Destroy();
    manager->Destroy();

    Logger::Instance().Info("Extracted " + std::to_string(m_textures.size()) + " textures");
    return ConversionError();
}

void ImageExporter::ExtractTexturesRecursive(FbxNode* node, const std::string& outputDir) {
    if (!node) return;

    FbxNodeAttribute* attr = node->GetNodeAttribute();
    if (attr) {
        FbxNodeAttribute::EType type = attr->GetAttributeType();

        if (type == FbxNodeAttribute::eMesh ||
            type == FbxNodeAttribute::eNurbs ||
            type == FbxNodeAttribute::ePatch) {

            FbxGeometryConverter converter(node->GetFbxManager());

            FbxMesh* mesh = nullptr;
            if (type == FbxNodeAttribute::eMesh) {
                mesh = node->GetMesh();
            } else {
                FbxNodeAttribute* triAttr = converter.Triangulate(attr, true, true);
                if (triAttr && triAttr->GetAttributeType() == FbxNodeAttribute::eMesh) {
                    mesh = static_cast<FbxMesh*>(triAttr);
                }
            }

            if (mesh) {
                int materialCount = mesh->GetElementMaterialCount();
                for (int materialIndex = 0; materialIndex < materialCount; ++materialIndex) {
                    FbxGeometryElementMaterial* materialElement = mesh->GetElementMaterial(materialIndex);

                    FbxSurfaceMaterial* material = node->GetMaterial(materialElement->GetIndexArray().GetAt(0));
                    if (material) {
                        ExtractMaterialTextures(material, outputDir);
                    }
                }
            }
        }
    }

    for (int i = 0; i < node->GetChildCount(); ++i) {
        ExtractTexturesRecursive(node->GetChild(i), outputDir);
    }
}

void ImageExporter::ExtractMaterialTextures(FbxSurfaceMaterial* material, const std::string& outputDir) {
    if (!material) return;

    FbxProperty property;

    property = material->FindProperty(FbxSurfaceMaterial::sDiffuse);
    if (property.IsValid()) {
        ExtractTextureFromProperty(property, outputDir, "diffuse");
    }

    property = material->FindProperty(FbxSurfaceMaterial::sNormalMap);
    if (property.IsValid()) {
        ExtractTextureFromProperty(property, outputDir, "normal");
    }

    property = material->FindProperty(FbxSurfaceMaterial::sSpecular);
    if (property.IsValid()) {
        ExtractTextureFromProperty(property, outputDir, "specular");
    }
}

void ImageExporter::ExtractTextureFromProperty(FbxProperty& property, const std::string& outputDir, const std::string& type) {
    if (!property.IsValid()) return;

    int textureCount = property.GetSrcObjectCount<FbxTexture>();
    for (int i = 0; i < textureCount; ++i) {
        FbxTexture* texture = property.GetSrcObject<FbxTexture>(i);
        if (!texture) continue;

        FbxFileTexture* fileTexture = FbxCast<FbxFileTexture>(texture);
        if (fileTexture) {
            std::string fileName = fileTexture->GetFileName();

            size_t lastSlash = fileName.find_last_of("/\\");
            if (lastSlash != std::string::npos) {
                fileName = fileName.substr(lastSlash + 1);
            }

            std::string::size_type dotPos = fileName.find_last_of('.');
            if (dotPos != std::string::npos) {
                std::string baseName = fileName.substr(0, dotPos);
                std::string ext = fileName.substr(dotPos);

                TextureInfo info;
                info.name = baseName + "_" + type + ext;
                info.originalPath = fileTexture->GetFileName();

                std::ifstream file(info.originalPath, std::ios::binary | std::ios::ate);
                if (!file.is_open()) {
                    file = UnicodePath::OpenIfstream(info.originalPath, std::ios::binary | std::ios::ate);
                }
                if (file.is_open()) {
                    std::streamsize size = file.tellg();
                    file.seekg(0, std::ios::beg);
                    info.imageData.resize(size);
                    if (file.read(reinterpret_cast<char*>(info.imageData.data()), size)) {
                        m_textures.push_back(info);
                        Logger::Instance().Info("Found texture: " + info.name);
                    }
                }
            }
        }

        FbxLayeredTexture* layeredTexture = FbxCast<FbxLayeredTexture>(texture);
        if (layeredTexture) {
            int layeredCount = layeredTexture->GetSrcObjectCount<FbxTexture>();
            for (int j = 0; j < layeredCount; ++j) {
                FbxTexture* layeredTex = layeredTexture->GetSrcObject<FbxTexture>(j);
                if (layeredTex) {
                    FbxFileTexture* layeredFileTex = FbxCast<FbxFileTexture>(layeredTex);
                    if (layeredFileTex) {
                        Logger::Instance().Info("Found layered texture: " + std::string(layeredFileTex->GetFileName()));
                    }
                }
            }
        }
    }
}

ConversionError ImageExporter::RenderMeshToImage(const std::string& fbxPath, const std::string& outputPath,
                                               const MeshRenderSettings& settings) {
    FbxManager* manager = FbxManager::Create();
    if (!manager) {
        return ConversionError(ErrorCode::FBX_SDK_INIT_FAILED,
            ErrorCodeToString(ErrorCode::FBX_SDK_INIT_FAILED), "Failed to create FbxManager");
    }

    FbxIOSettings* ios = FbxIOSettings::Create(manager, IOSROOT);
    manager->SetIOSettings(ios);

    FbxImporter* importer = FbxImporter::Create(manager, "");
    std::string safeFbxPath2 = UnicodePath::GetFBXSafePath(fbxPath);
    if (!importer->Initialize(safeFbxPath2.c_str(), -1, ios)) {
        return ConversionError(ErrorCode::FBX_LOAD_FAILED,
            ErrorCodeToString(ErrorCode::FBX_LOAD_FAILED),
            importer->GetStatus().GetErrorString());
    }

    FbxScene* scene = FbxScene::Create(manager, "");
    if (!importer->Import(scene)) {
        UnicodePath::CleanupTempFBX(safeFbxPath2);
        return ConversionError(ErrorCode::FBX_LOAD_FAILED,
            ErrorCodeToString(ErrorCode::FBX_LOAD_FAILED), "Failed to import scene");
    }
    UnicodePath::CleanupTempFBX(safeFbxPath2);

    FbxGeometryConverter converter(manager);
    converter.Triangulate(scene, true);

    FbxNode* rootNode = scene->GetRootNode();
    if (!rootNode) {
        return ConversionError(ErrorCode::FBX_LOAD_FAILED,
            ErrorCodeToString(ErrorCode::FBX_LOAD_FAILED), "No root node");
    }

    Logger::Instance().Info("Rendering mesh to image: " + outputPath);
    Logger::Instance().Info("  Resolution: " + std::to_string(settings.width) + "x" + std::to_string(settings.height));
    Logger::Instance().Info("  Frames: " + std::to_string(settings.frameCount));

    std::vector<unsigned char> imageData(settings.width * settings.height * 4);

    for (int y = 0; y < settings.height; ++y) {
        for (int x = 0; x < settings.width; ++x) {
            int idx = (y * settings.width + x) * 4;
            imageData[idx + 0] = static_cast<unsigned char>(settings.backgroundColor[0]);
            imageData[idx + 1] = static_cast<unsigned char>(settings.backgroundColor[1]);
            imageData[idx + 2] = static_cast<unsigned char>(settings.backgroundColor[2]);
            imageData[idx + 3] = static_cast<unsigned char>(settings.backgroundColor[3]);
        }
    }

    auto file = UnicodePath::OpenOfstream(outputPath, std::ios::binary);
    if (!file.is_open()) {
        return ConversionError(ErrorCode::JSON_WRITE_FAILED,
            ErrorCodeToString(ErrorCode::JSON_WRITE_FAILED), "Failed to create output file");
    }

    WriteTGAFile(file, imageData, settings.width, settings.height);
    file.close();

    importer->Destroy();
    scene->Destroy();
    manager->Destroy();

    Logger::Instance().Info("Image saved: " + outputPath);
    return ConversionError();
}

void ImageExporter::WriteTGAFile(std::ofstream& file, const std::vector<unsigned char>& data, int width, int height) {
    unsigned char header[18] = {0};
    header[2] = 2;
    header[12] = width & 0xFF;
    header[13] = (width >> 8) & 0xFF;
    header[14] = height & 0xFF;
    header[15] = (height >> 8) & 0xFF;
    header[16] = 32;
    header[17] = 0x20;

    file.write(reinterpret_cast<char*>(header), 18);
    file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

ConversionError ImageExporter::GenerateSpriteSheet(const std::vector<TextureInfo>& textures,
                                                  const std::string& outputPath,
                                                  int spriteWidth, int spriteHeight) {
    if (textures.empty()) {
        return ConversionError(ErrorCode::INVALID_CONFIG,
            ErrorCodeToString(ErrorCode::INVALID_CONFIG), "No textures to combine");
    }

    int columns = static_cast<int>(std::sqrt(static_cast<double>(textures.size()))) + 1;
    int rows = (textures.size() + columns - 1) / columns;

    int sheetWidth = columns * spriteWidth;
    int sheetHeight = rows * spriteHeight;

    std::vector<unsigned char> sheetData(sheetWidth * sheetHeight * 4, 0);

    for (size_t i = 0; i < textures.size() && i < static_cast<size_t>(columns * rows); ++i) {
        const auto& tex = textures[i];
        int col = static_cast<int>(i % columns);
        int row = static_cast<int>(i / columns);

        int destX = col * spriteWidth;
        int destY = row * spriteHeight;

        for (int y = 0; y < tex.height && y < spriteHeight; ++y) {
            for (int x = 0; x < tex.width && x < spriteWidth; ++x) {
                int srcIdx = (y * tex.width + x) * tex.channels;
                int destIdx = ((destY + y) * sheetWidth + (destX + x)) * 4;

                if (tex.channels >= 3) {
                    sheetData[destIdx + 0] = tex.imageData[srcIdx + 0];
                    sheetData[destIdx + 1] = tex.imageData[srcIdx + 1];
                    sheetData[destIdx + 2] = tex.imageData[srcIdx + 2];
                    sheetData[destIdx + 3] = (tex.channels >= 4) ? tex.imageData[srcIdx + 3] : 255;
                }
            }
        }

        SpriteFrame frame;
        frame.name = tex.name;
        frame.x = destX;
        frame.y = destY;
        frame.width = spriteWidth;
        frame.height = spriteHeight;
        m_sprites.push_back(frame);
    }

    auto file2 = UnicodePath::OpenOfstream(outputPath, std::ios::binary);
    if (!file2.is_open()) {
        return ConversionError(ErrorCode::JSON_WRITE_FAILED,
            ErrorCodeToString(ErrorCode::JSON_WRITE_FAILED), "Failed to create sprite sheet");
    }

    unsigned char header[18] = {0};
    header[2] = 2;
    header[12] = sheetWidth & 0xFF;
    header[13] = (sheetWidth >> 8) & 0xFF;
    header[14] = sheetHeight & 0xFF;
    header[15] = (sheetHeight >> 8) & 0xFF;
    header[16] = 32;
    header[17] = 0x20;

    file2.write(reinterpret_cast<char*>(header), 18);
    file2.write(reinterpret_cast<const char*>(sheetData.data()), static_cast<std::streamsize>(sheetData.size()));
    file2.close();

    Logger::Instance().Info("Sprite sheet saved: " + outputPath);
    Logger::Instance().Info("  Size: " + std::to_string(sheetWidth) + "x" + std::to_string(sheetHeight));
    Logger::Instance().Info("  Sprites: " + std::to_string(m_sprites.size()));

    return ConversionError();
}
