#include <gtest/gtest.h>
#include "KeyframeSimplifier.h"
#include "AnimationData.h"

namespace KeyframeSimplifierTest {

class KeyframeSimplifierTestFixture : public ::testing::Test {
protected:
    void SetUp() override {
        simplifier = std::make_unique<KeyframeSimplifier>();
        config.positionEpsilon = 0.01f;
        config.rotationEpsilon = 0.1f;
        config.scaleEpsilon = 0.001f;
    }

    std::unique_ptr<KeyframeSimplifier> simplifier;
    SimplifyConfig config;
};

TEST_F(KeyframeSimplifierTestFixture, IsConstantTrack_Empty) {
    std::vector<Bone2DKeyframe> keyframes;
    EXPECT_FALSE(simplifier->IsConstantTrack(keyframes));
}

TEST_F(KeyframeSimplifierTestFixture, IsConstantTrack_Single) {
    std::vector<Bone2DKeyframe> keyframes;
    Bone2DKeyframe kf;
    kf.transform.x = 1.0f;
    kf.transform.y = 2.0f;
    kf.transform.rotation = 30.0f;
    keyframes.push_back(kf);
    EXPECT_FALSE(simplifier->IsConstantTrack(keyframes));
}

TEST_F(KeyframeSimplifierTestFixture, IsConstantTrack_Different) {
    std::vector<Bone2DKeyframe> keyframes;
    Bone2DKeyframe kf1, kf2;
    kf1.transform.x = 1.0f;
    kf2.transform.x = 2.0f;
    keyframes.push_back(kf1);
    keyframes.push_back(kf2);
    EXPECT_FALSE(simplifier->IsConstantTrack(keyframes));
}

TEST_F(KeyframeSimplifierTestFixture, IsConstantTrack_Identical) {
    std::vector<Bone2DKeyframe> keyframes;
    Bone2DKeyframe kf;
    kf.transform.x = 1.0f;
    kf.transform.y = 2.0f;
    kf.transform.rotation = 30.0f;
    keyframes.push_back(kf);
    keyframes.push_back(kf);
    keyframes.push_back(kf);
    EXPECT_TRUE(simplifier->IsConstantTrack(keyframes));
}

TEST_F(KeyframeSimplifierTestFixture, DouglasPeucker_Linear) {
    std::vector<float> values = {0.0f, 1.0f, 2.0f, 3.0f, 4.0f};
    std::vector<float> times = {0.0f, 0.1f, 0.2f, 0.3f, 0.4f};
    auto result = simplifier->DouglasPeucker(values, times, 0.01f);
    EXPECT_EQ(result.size(), 2UL);
    EXPECT_EQ(result[0].time, 0.0f);
    EXPECT_EQ(result[1].time, 0.4f);
}

TEST_F(KeyframeSimplifierTestFixture, DouglasPeucker_SinglePoint) {
    std::vector<float> values = {1.0f};
    std::vector<float> times = {0.0f};
    auto result = simplifier->DouglasPeucker(values, times, 0.01f);
    EXPECT_EQ(result.size(), 1UL);
}

TEST_F(KeyframeSimplifierTestFixture, DouglasPeucker_NoSimplification) {
    std::vector<float> values = {0.0f, 0.0f, 10.0f, 0.0f, 0.0f};
    std::vector<float> times = {0.0f, 0.1f, 0.2f, 0.3f, 0.4f};
    auto result = simplifier->DouglasPeucker(values, times, 0.01f);
    EXPECT_GT(result.size(), 2UL);
}

TEST_F(KeyframeSimplifierTestFixture, SimplifyPositionTrack_Basic) {
    std::vector<Bone2DKeyframe> keyframes;
    for (int i = 0; i <= 10; ++i) {
        Bone2DKeyframe kf;
        kf.time = static_cast<float>(i) * 0.1f;
        kf.transform.x = static_cast<float>(i) * 10.0f;
        kf.transform.y = static_cast<float>(i) * 5.0f;
        keyframes.push_back(kf);
    }

    auto result = simplifier->SimplifyPositionTrack(keyframes, 0.01f);
    EXPECT_LE(result.size(), keyframes.size());
    EXPECT_GT(result.size(), 0UL);

    for (const auto& kf : result) {
        EXPECT_GE(kf.time, 0.0f);
        EXPECT_LE(kf.time, 1.0f);
    }
}

TEST_F(KeyframeSimplifierTestFixture, SimplifyRotationTrack_Unwrap) {
    std::vector<Bone2DKeyframe> keyframes;
    for (int i = 0; i <= 10; ++i) {
        Bone2DKeyframe kf;
        kf.time = static_cast<float>(i) * 0.1f;
        kf.transform.rotation = static_cast<float>(i) * 20.0f;
        keyframes.push_back(kf);
    }

    auto result = simplifier->SimplifyRotationTrack(keyframes, 0.1f);
    EXPECT_LE(result.size(), keyframes.size());
    EXPECT_GT(result.size(), 0UL);
}

TEST_F(KeyframeSimplifierTestFixture, SimplifyScaleTrack_Basic) {
    std::vector<Bone2DKeyframe> keyframes;
    for (int i = 0; i <= 10; ++i) {
        Bone2DKeyframe kf;
        kf.time = static_cast<float>(i) * 0.1f;
        kf.transform.scaleX = 1.0f + static_cast<float>(i) * 0.01f;
        kf.transform.scaleY = 1.0f + static_cast<float>(i) * 0.01f;
        keyframes.push_back(kf);
    }

    auto result = simplifier->SimplifyScaleTrack(keyframes, 0.001f);
    EXPECT_LE(result.size(), keyframes.size());
}

TEST_F(KeyframeSimplifierTestFixture, MergeSimplifiedTracks_Complete) {
    std::vector<Bone2DKeyframe> posTrack, rotTrack, scaleTrack;

    Bone2DKeyframe kf1, kf2, kf3;
    kf1.time = 0.0f;
    kf1.transform.x = 10.0f;
    kf1.transform.y = 20.0f;
    posTrack.push_back(kf1);

    kf2.time = 0.5f;
    kf2.transform.x = 30.0f;
    kf2.transform.y = 40.0f;
    posTrack.push_back(kf2);

    kf1.time = 0.0f;
    kf1.transform.rotation = 45.0f;
    rotTrack.push_back(kf1);
    kf2.time = 0.5f;
    kf2.transform.rotation = 90.0f;
    rotTrack.push_back(kf2);

    kf1.time = 0.0f;
    kf1.transform.scaleX = 0.1f;
    kf1.transform.scaleY = 0.1f;
    scaleTrack.push_back(kf1);
    kf2.time = 0.5f;
    kf2.transform.scaleX = 0.2f;
    kf2.transform.scaleY = 0.2f;
    scaleTrack.push_back(kf2);

    auto result = simplifier->MergeSimplifiedTracks(posTrack, rotTrack, scaleTrack);
    EXPECT_EQ(result.size(), 2UL);
}

TEST_F(KeyframeSimplifierTestFixture, Simplify_ConstantTrack) {
    Skeleton2DData skeleton;
    skeleton.name = "test";
    skeleton.duration = 1.0;
    skeleton.startTime = 0.0;

    Bone2DTrack track;
    track.boneName = "bone1";
    track.parentName = "";

    for (int i = 0; i < 10; ++i) {
        Bone2DKeyframe kf;
        kf.time = static_cast<float>(i) * 0.1f;
        kf.transform.x = 100.0f;
        kf.transform.y = 200.0f;
        kf.transform.rotation = 45.0f;
        kf.transform.scaleX = 0.1f;
        kf.transform.scaleY = 0.1f;
        track.keyframes.push_back(kf);
    }

    skeleton.tracks.push_back(track);

    auto result = simplifier->Simplify(skeleton, config);
    EXPECT_EQ(result.tracks.size(), 1UL);
    EXPECT_LE(result.tracks[0].keyframes.size(), 3UL);
}

TEST_F(KeyframeSimplifierTestFixture, Simplify_NormalTrack) {
    Skeleton2DData skeleton;
    skeleton.name = "test";
    skeleton.duration = 1.0;
    skeleton.startTime = 0.0;

    Bone2DTrack track;
    track.boneName = "bone1";
    track.parentName = "";

    for (int i = 0; i <= 10; ++i) {
        Bone2DKeyframe kf;
        kf.time = static_cast<float>(i) * 0.1f;
        kf.transform.x = static_cast<float>(i) * 10.0f;
        kf.transform.y = static_cast<float>(i) * 5.0f;
        kf.transform.rotation = static_cast<float>(i) * 20.0f;
        kf.transform.scaleX = 1.0f + static_cast<float>(i) * 0.01f;
        kf.transform.scaleY = 1.0f + static_cast<float>(i) * 0.01f;
        track.keyframes.push_back(kf);
    }

    skeleton.tracks.push_back(track);

    auto result = simplifier->Simplify(skeleton, config);
    EXPECT_EQ(result.tracks.size(), 1UL);
    EXPECT_LE(result.tracks[0].keyframes.size(), track.keyframes.size());
}

}
