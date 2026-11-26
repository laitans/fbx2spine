#include <gtest/gtest.h>
#include "SpineExporter.h"
#include "AnimationData.h"

namespace SpineExporterTest {

class SpineExporterTestFixture : public ::testing::Test {
protected:
    void SetUp() override {
        exporter = std::make_unique<SpineExporter>();
        config.positionPrecision = 2;
        config.rotationPrecision = 2;
        config.scalePrecision = 3;
        config.timePrecision = 4;
    }

    std::unique_ptr<SpineExporter> exporter;
    ExportConfig config;
};

TEST_F(SpineExporterTestFixture, BuildSetupPose_Basic) {
    Skeleton2DData skeleton2D;
    skeleton2D.name = "test";

    Bone2DTrack track;
    track.boneName = "root";
    track.parentName = "";

    Bone2DKeyframe kf;
    kf.transform.x = 100.0f;
    kf.transform.y = 200.0f;
    kf.transform.rotation = 45.0f;
    kf.transform.scaleX = 0.1f;
    kf.transform.scaleY = 0.1f;
    track.keyframes.push_back(kf);
    skeleton2D.tracks.push_back(track);

    SpineSkeletonData spineData;
    exporter->BuildSetupPose(skeleton2D, spineData);

    EXPECT_EQ(spineData.bones.size(), 1UL);
    EXPECT_EQ(spineData.bones[0].name, "root");
    EXPECT_EQ(spineData.bones[0].parent, "");
    EXPECT_FLOAT_EQ(spineData.bones[0].x, 100.0f);
    EXPECT_FLOAT_EQ(spineData.bones[0].y, 200.0f);
    EXPECT_FLOAT_EQ(spineData.bones[0].rotation, 45.0f);
    EXPECT_FLOAT_EQ(spineData.bones[0].scaleX, 1.1f);
    EXPECT_FLOAT_EQ(spineData.bones[0].scaleY, 1.1f);
}

TEST_F(SpineExporterTestFixture, BuildSetupPose_MultipleBones) {
    Skeleton2DData skeleton2D;
    skeleton2D.name = "test";

    Bone2DTrack track1;
    track1.boneName = "root";
    track1.parentName = "";
    Bone2DKeyframe kf1;
    kf1.transform.x = 0.0f;
    kf1.transform.y = 0.0f;
    track1.keyframes.push_back(kf1);
    skeleton2D.tracks.push_back(track1);

    Bone2DTrack track2;
    track2.boneName = "child";
    track2.parentName = "root";
    Bone2DKeyframe kf2;
    kf2.transform.x = 50.0f;
    kf2.transform.y = 100.0f;
    track2.keyframes.push_back(kf2);
    skeleton2D.tracks.push_back(track2);

    SpineSkeletonData spineData;
    exporter->BuildSetupPose(skeleton2D, spineData);

    EXPECT_EQ(spineData.bones.size(), 2UL);
    EXPECT_EQ(spineData.bones[0].name, "root");
    EXPECT_EQ(spineData.bones[1].name, "child");
    EXPECT_EQ(spineData.bones[1].parent, "root");
}

TEST_F(SpineExporterTestFixture, BuildSetupPose_EmptyTracks) {
    Skeleton2DData skeleton2D;
    skeleton2D.name = "test";

    SpineSkeletonData spineData;
    exporter->BuildSetupPose(skeleton2D, spineData);

    EXPECT_EQ(spineData.bones.size(), 0UL);
}

}
