#include <gtest/gtest.h>
#include "MathUtils.h"

namespace MathUtilsTest {

TEST(DegToRadTest, BasicConversions) {
    EXPECT_FLOAT_EQ(MathUtils::DegToRad(0.0f), 0.0f);
    EXPECT_NEAR(MathUtils::DegToRad(90.0f), MathUtils::PI / 2.0f, 0.0001f);
    EXPECT_NEAR(MathUtils::DegToRad(180.0f), MathUtils::PI, 0.0001f);
    EXPECT_NEAR(MathUtils::DegToRad(360.0f), 2.0f * MathUtils::PI, 0.0001f);
    EXPECT_NEAR(MathUtils::DegToRad(-90.0f), -MathUtils::PI / 2.0f, 0.0001f);
}

TEST(RadToDegTest, BasicConversions) {
    EXPECT_FLOAT_EQ(MathUtils::RadToDeg(0.0f), 0.0f);
    EXPECT_NEAR(MathUtils::RadToDeg(MathUtils::PI), 180.0f, 0.0001f);
    EXPECT_NEAR(MathUtils::RadToDeg(2.0f * MathUtils::PI), 360.0f, 0.0001f);
    EXPECT_NEAR(MathUtils::RadToDeg(-MathUtils::PI / 2.0f), -90.0f, 0.0001f);
}

TEST(NormalizeAngleTest, AngleWrapping) {
    EXPECT_FLOAT_EQ(MathUtils::NormalizeAngle(0.0f), 0.0f);
    EXPECT_FLOAT_EQ(MathUtils::NormalizeAngle(180.0f), 180.0f);
    EXPECT_FLOAT_EQ(MathUtils::NormalizeAngle(-180.0f), -180.0f);
    EXPECT_FLOAT_EQ(MathUtils::NormalizeAngle(360.0f), 0.0f);
    EXPECT_FLOAT_EQ(MathUtils::NormalizeAngle(-360.0f), 0.0f);
    EXPECT_FLOAT_EQ(MathUtils::NormalizeAngle(190.0f), -170.0f);
    EXPECT_FLOAT_EQ(MathUtils::NormalizeAngle(-190.0f), 170.0f);
    EXPECT_FLOAT_EQ(MathUtils::NormalizeAngle(540.0f), 180.0f);
    EXPECT_FLOAT_EQ(MathUtils::NormalizeAngle(-540.0f), -180.0f);
}

TEST(RoundToTest, RoundingBehavior) {
    EXPECT_EQ(MathUtils::RoundTo(0.4f), 0);
    EXPECT_EQ(MathUtils::RoundTo(0.5f), 1);
    EXPECT_EQ(MathUtils::RoundTo(0.6f), 1);
    EXPECT_EQ(MathUtils::RoundTo(-0.4f), 0);
    EXPECT_EQ(MathUtils::RoundTo(-0.5f), -1);
    EXPECT_EQ(MathUtils::RoundTo(-0.6f), -1);
    EXPECT_EQ(MathUtils::RoundTo(1.5f), 2);
    EXPECT_EQ(MathUtils::RoundTo(2.5f), 3);
}

TEST(UnwrapAngleTest, AngleContinuity) {
    EXPECT_FLOAT_EQ(MathUtils::UnwrapAngle(0.0f, 10.0f), 10.0f);
    EXPECT_FLOAT_EQ(MathUtils::UnwrapAngle(10.0f, 0.0f), -10.0f);
    EXPECT_FLOAT_EQ(MathUtils::UnwrapAngle(170.0f, -170.0f), -170.0f);
    EXPECT_FLOAT_EQ(MathUtils::UnwrapAngle(-170.0f, 170.0f), 170.0f);
    EXPECT_FLOAT_EQ(MathUtils::UnwrapAngle(0.0f, 190.0f), -170.0f);
    EXPECT_FLOAT_EQ(MathUtils::UnwrapAngle(0.0f, -190.0f), 170.0f);
}

}
