#pragma once

#include <string>

enum class ErrorCode : int {
    SUCCESS = 0,
    FBX_LOAD_FAILED = 1001,
    FBX_NO_ANIMATION = 1002,
    FBX_SDK_INIT_FAILED = 1003,
    PROJECTION_FAILED = 2001,
    INVALID_PROJECTION_MODE = 2002,
    RETARGET_FAILED = 3001,
    MAPPING_FILE_NOT_FOUND = 3002,
    BONE_NOT_FOUND = 3003,
    SIMPLIFICATION_FAILED = 4001,
    SPINE_EXPORT_FAILED = 5001,
    JSON_WRITE_FAILED = 5002,
    INVALID_CONFIG = 6001,
    FILE_NOT_FOUND = 6002,
    UNKNOWN_ERROR = 9999
};

struct ConversionError {
    ErrorCode code;
    std::string message;
    std::string detail;

    ConversionError() : code(ErrorCode::SUCCESS), message(""), detail("") {}
    ConversionError(ErrorCode c, const std::string& m, const std::string& d = "")
        : code(c), message(m), detail(d) {}

    std::string ToString() const {
        if (message.empty()) return "Success";
        std::string result = message;
        if (!detail.empty()) result += " (" + detail + ")";
        return result;
    }

    bool IsSuccess() const { return code == ErrorCode::SUCCESS; }
};

inline std::string ErrorCodeToString(ErrorCode code) {
    switch (code) {
        case ErrorCode::SUCCESS: return "Success";
        case ErrorCode::FBX_LOAD_FAILED: return "Failed to load FBX file";
        case ErrorCode::FBX_NO_ANIMATION: return "No animation found in FBX file";
        case ErrorCode::FBX_SDK_INIT_FAILED: return "FBX SDK initialization failed";
        case ErrorCode::PROJECTION_FAILED: return "Projection transformation failed";
        case ErrorCode::INVALID_PROJECTION_MODE: return "Invalid projection mode";
        case ErrorCode::RETARGET_FAILED: return "Bone retargeting failed";
        case ErrorCode::MAPPING_FILE_NOT_FOUND: return "Bone mapping file not found";
        case ErrorCode::BONE_NOT_FOUND: return "Bone not found in skeleton";
        case ErrorCode::SIMPLIFICATION_FAILED: return "Keyframe simplification failed";
        case ErrorCode::SPINE_EXPORT_FAILED: return "Spine JSON export failed";
        case ErrorCode::JSON_WRITE_FAILED: return "Failed to write JSON file";
        case ErrorCode::INVALID_CONFIG: return "Invalid conversion configuration";
        case ErrorCode::FILE_NOT_FOUND: return "File not found";
        case ErrorCode::UNKNOWN_ERROR: return "Unknown error";
    }
    return "Unknown error code";
}
