#include <cstdint>
#include <gtest/gtest.h>
#include <utility>
#include <vector>



import bd;
import scsi.mmc;
import utils.endian;

using namespace gpsxre;


// DI and DDS of a BD-R DL with spare areas (ISA0 0x1000, OSA 0x1800, ISA1 0x2000 clusters)
TEST(BD, GetLayersRecordable)
{
    const uint32_t paa[2][2] = {
        { 0x020000, 0x194E7E },
        { 0x26B180, 0x3DFFFE }
    };

    const uint32_t unit_size = sizeof(READ_DISC_STRUCTURE_DiscInformationUnit) + 100;
    std::vector<uint8_t> di_units(2 * unit_size, 0);
    for(uint32_t i = 0; i < 2; ++i)
    {
        auto &unit = (READ_DISC_STRUCTURE_DiscInformationUnit &)di_units[i * unit_size];
        unit.header.identifier[0] = 'D';
        unit.header.identifier[1] = 'I';
        unit.header.format = 1;
        unit.header.layer = i;

        auto &body = (READ_DISC_STRUCTURE_DiscInformationBody1 &)unit.body[0];
        body.layers_count = 2;
        body.first_aun = endian_swap(paa[i][0]);
        body.last_aun = endian_swap(paa[i][1]);
    }

    std::vector<uint8_t> dds(sizeof(READ_DISC_STRUCTURE_DDS), 0);
    auto &d = (READ_DISC_STRUCTURE_DDS &)dds[0];
    d.identifier[0] = 'D';
    d.identifier[1] = 'S';
    d.isa0_size = endian_swap<uint32_t>(0x1000);
    d.osa_size = endian_swap<uint32_t>(0x1800);
    d.isa1_size = endian_swap<uint32_t>(0x2000);

    const std::vector<std::pair<uint32_t, uint32_t>> expected = {
        { 0x120000,  11891712 },
        { 0x1388C00, 11760640 }
    };
    auto layers = bd::get_layers(di_units, dds, false);
    EXPECT_EQ(layers, expected);
    EXPECT_EQ(bd::LBA_to_PSN(0, layers), 0x120000u);
    EXPECT_EQ(bd::LBA_to_PSN(11891711, layers), 0x120000u + 11891711);
    EXPECT_EQ(bd::LBA_to_PSN(11891712, layers), 0x1388C00u);

    // OmniDrive address is shifted by the inner spare area, lead-in is not
    EXPECT_EQ(bd::lba_to_omnidrive(0, layers), 0x20000);
    EXPECT_EQ(bd::lba_to_omnidrive(11891712, layers), 11891712 + 0x20000);
    EXPECT_EQ(bd::lba_to_omnidrive(-1, layers), -1);

    // without DDS the layers are the whole data zones
    const std::vector<std::pair<uint32_t, uint32_t>> expected_zones = {
        { 0x100000,  12219392 },
        { 0x1358C00, 12219392 }
    };
    EXPECT_EQ(bd::get_layers(di_units, std::vector<uint8_t>(), false), expected_zones);
}


TEST(BD, LBAToPSN)
{
    // DI of a three layer BD-ROM (redump 134225), every layer starts at its own PSN
    const std::vector<std::pair<uint32_t, uint32_t>> layers = {
        { 0x100000,  16292864 },
        { 0x2F76400, 16292864 },
        { 0x4100000, 14804384 }
    };

    EXPECT_EQ(bd::LBA_to_PSN(bd::LBA_START, layers), 0u);
    EXPECT_EQ(bd::LBA_to_PSN(16292863, layers), 0x100000u + 16292863);
    EXPECT_EQ(bd::LBA_to_PSN(16292864, layers), 0x2F76400u);
    EXPECT_EQ(bd::LBA_to_PSN(32585728 + 4321, layers), 0x4100000u + 4321);

    // OmniDrive address of a pressed disc is the LBA
    EXPECT_EQ(bd::lba_to_omnidrive(16292864, layers), 16292864);
    EXPECT_EQ(bd::lba_to_omnidrive(bd::LBA_START, layers), bd::LBA_START);

    // without layers PSN = LBA + 0x100000
    EXPECT_EQ(bd::LBA_to_PSN(16292864, std::vector<std::pair<uint32_t, uint32_t>>()), 0x100000u + 16292864);
}
