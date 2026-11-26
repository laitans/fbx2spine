#include <gtest/gtest.h>
#include "ErrorCode.h"

namespace ErrorCodeTest {

TEST(ErrorCodeTest, SuccessIsZero) {
    EXPECT_EQ(static_cast<int>(ErrorCode::SUCCESS), 0);
}

TEST(ErrorCodeTest, ErrorCodeToString) {
    EXPECT_EQ(ErrorCodeToString(ErrorCode::SUCCESS), "Success");
    EXPECT_EQ(ErrorCodeToString(ErrorCode::FBX_LOAD_FAILED), "Failed to load FBX file");
    EXPECT_EQ(ErrorCodeToString(ErrorCode::FBX_NO_ANIMATION), "No animation found in FBX file");
    EXPECT_EQ(ErrorCodeToString(ErrorCode::FBX_SDK_INIT_FAILED), "FBX SDK initialization failed");
    EXPECT_EQ(ErrorCodeToString(ErrorCode::PROJECTION_FAILED), "Projection transformation failed");
    EXPECT_EQ(ErrorCodeToString(ErrorCode::RETARGET_FAILED), "Bone retargeting failed");
    EXPECT_EQ(ErrorCodeToString(ErrorCode::SIMPLIFICATION_FAILED), "Keyframe simplification failed");
    EXPECT_EQ(ErrorCodeToString(ErrorCode::SPINE_EXPORT_FAILED), "Spine JSON export failed");
    EXPECT_EQ(ErrorCodeToString(ErrorCode::INVALID_CONFIG), "Invalid conversion configuration");
    EXPECT_EQ(ErrorCodeToString(ErrorCode::UNKNOWN_ERROR), "Unknown error");
}

TEST(ConversionErrorTest, DefaultConstruction) {
    ConversionError err;
    EXPECT_TRUE(err.IsSuccess());
    EXPECT_EQ(err.code, ErrorCode::SUCCESS);
    EXPECT_EQ(err.message, "");
    EXPECT_EQ(err.detail, "");
}

TEST(ConversionErrorTest, ConstructionWithValues) {
    ConversionError err(ErrorCode::FBX_LOAD_FAILED, "Test error message", "Detailed info");
    EXPECT_FALSE(err.IsSuccess());
    EXPECT_EQ(err.code, ErrorCode::FBX_LOAD_FAILED);
    EXPECT_EQ(err.message, "Test error message");
    EXPECT_EQ(err.detail, "Detailed info");
}

TEST(ConversionErrorTest, ToString_Success) {
    ConversionError err;
    EXPECT_EQ(err.ToString(), "Success");
}

TEST(ConversionErrorTest, ToString_WithMessage) {
    ConversionError err(ErrorCode::FBX_LOAD_FAILED, "Test message");
    EXPECT_EQ(err.ToString(), "Test message");
}

TEST(ConversionErrorTest, ToString_WithDetail) {
    ConversionError err(ErrorCode::FBX_LOAD_FAILED, "Test message", "Some detail");
    EXPECT_EQ(err.ToString(), "Test message (Some detail)");
}

}
