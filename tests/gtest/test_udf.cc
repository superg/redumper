#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <optional>

import filesystem.udf_size;

using namespace gpsxre;


// partition, reserve volume descriptor sequence, anchor (Redump 93203)
TEST(UDF, VolumeSizeAnchorAfterReserveVDS)
{
    udf::VolumeSize vs;
    EXPECT_EQ(vs.limit(), std::nullopt);

    vs.primary_anchor(23728959, 32768, 2048);
    EXPECT_EQ(vs.limit(), std::nullopt);

    vs.partition(277 + 23728682);
    EXPECT_EQ(vs.metadata_end(), 23728975);
    EXPECT_EQ(vs.count(), std::nullopt);
    EXPECT_EQ(vs.limit(), 23728976);

    vs.anchor(23728975);
    EXPECT_EQ(vs.count(), 23728976);
    EXPECT_EQ(vs.limit(), 23728976);
}


// partition, reserve volume descriptor sequence, padding, anchor (Redump 94814)
TEST(UDF, VolumeSizeAnchorAfterPadding)
{
    udf::VolumeSize vs;

    // main volume descriptor sequence comes before the primary anchor
    vs.partition(18965312);
    vs.primary_anchor(18965312, 32768, 2048);
    EXPECT_EQ(vs.limit(), 18965329);

    for(uint32_t lba = 18965328; lba < 18965343; ++lba)
    {
        vs.sector(lba);
        EXPECT_EQ(vs.limit(), lba + 2);
    }
    EXPECT_FALSE(vs.search_failed());

    vs.anchor(18965343);
    EXPECT_EQ(vs.count(), 18965344);
    EXPECT_EQ(vs.limit(), 18965344);
}


// partition, anchor, reserve volume descriptor sequence, padding, anchor (issue 317 shape)
TEST(UDF, VolumeSizeAnchorBeforeReserveVDS)
{
    udf::VolumeSize vs;
    vs.primary_anchor(4038912, 32768, 2048);
    vs.partition(4038911);
    EXPECT_EQ(vs.limit(), 4038929);

    vs.anchor(4038911);
    EXPECT_EQ(vs.count(), 4039168);
    EXPECT_EQ(vs.limit(), 4039168);

    vs.anchor(4039167);
    EXPECT_EQ(vs.count(), 4039168);
}


TEST(UDF, VolumeSizeNoReserveVDS)
{
    udf::VolumeSize vs;
    vs.primary_anchor(0, 0, 2048);
    vs.partition(1000);
    EXPECT_EQ(vs.limit(), 1001);

    vs.anchor(1000);
    EXPECT_EQ(vs.count(), 1001);
}


TEST(UDF, VolumeSizeAnchorInsidePartitionIgnored)
{
    udf::VolumeSize vs;
    vs.primary_anchor(1000, 32768, 2048);
    vs.partition(1000);
    vs.anchor(500);
    EXPECT_EQ(vs.count(), std::nullopt);
    EXPECT_EQ(vs.limit(), 1017);
}


TEST(UDF, VolumeSizeSearchFails)
{
    udf::VolumeSize vs;
    vs.primary_anchor(1000, 32768, 2048);
    vs.partition(1000);

    for(uint32_t lba = 1016; lba < 1016 + udf::ANCHOR_DISTANCE; ++lba)
        vs.sector(lba);
    EXPECT_FALSE(vs.search_failed());
    EXPECT_EQ(vs.limit(), 1016 + udf::ANCHOR_DISTANCE + 1);

    vs.sector(1016 + udf::ANCHOR_DISTANCE);
    EXPECT_TRUE(vs.search_failed());
    EXPECT_EQ(vs.limit(), std::nullopt);
    EXPECT_EQ(vs.count(), std::nullopt);
}


// the limit only grows past a sector that was read
TEST(UDF, VolumeSizeUnreadableSectorStopsSearch)
{
    udf::VolumeSize vs;
    vs.primary_anchor(1000, 32768, 2048);
    vs.partition(1000);
    EXPECT_EQ(vs.limit(), 1017);

    vs.sector(1017);
    EXPECT_EQ(vs.limit(), 1017);

    vs.sector(1016);
    EXPECT_EQ(vs.limit(), 1018);
}


TEST(UDF, VolumeSizeRejectsOverflowingValues)
{
    udf::VolumeSize vs;
    vs.primary_anchor(std::numeric_limits<uint32_t>::max(), 32768, 2048);
    EXPECT_EQ(vs.reserve_end, 0);

    vs.partition(std::numeric_limits<uint32_t>::max() - 1);
    EXPECT_EQ(vs.limit(), std::nullopt);
}
