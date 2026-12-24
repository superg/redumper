#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <gtest/gtest.h>

import cd.cd;
import cd.cdrom;
import cd.ecc;
import cd.edc;

using namespace gpsxre;



using Erasures = std::array<uint8_t, CD_DATA_SIZE>;


// sector with pseudo-random content and generated EDC and ECC, mode 2 is form 1
Sector make_sector(uint8_t mode)
{
    Sector sector;

    auto data = (uint8_t *)&sector;
    for(uint32_t i = 0; i < sizeof(sector); ++i)
        data[i] = (uint8_t)(i * 31 + i / 7 + 13);

    std::copy_n(CD_DATA_SYNC, sizeof(CD_DATA_SYNC), sector.sync);
    sector.header.address = LBA_to_BCDMSF(12345);
    sector.header.mode = mode;

    if(mode == 1)
    {
        std::fill_n(sector.mode1.intermediate, sizeof(sector.mode1.intermediate), 0);
        sector.mode1.edc = edc_calculate(sector);
    }
    else
    {
        sector.mode2.xa.sub_header.submode = (uint8_t)CDXAMode::DATA;
        sector.mode2.xa.sub_header_copy = sector.mode2.xa.sub_header;
        sector.mode2.xa.form1.edc = edc_calculate(sector);
    }
    ecc_generate(sector);

    return sector;
}


bool sectors_equal(const Sector &sector1, const Sector &sector2)
{
    return !memcmp(&sector1, &sector2, sizeof(Sector));
}


// inverts a range of sector bytes and optionally flags it
void damage(Sector &sector, Erasures &erasures, uint32_t offset, uint32_t size, bool flag)
{
    auto data = (uint8_t *)&sector;
    for(uint32_t i = offset; i < offset + size; ++i)
    {
        data[i] ^= 0xFF;
        if(flag)
            erasures[i] = 1;
    }
}


TEST(ECC, GenerateVerify)
{
    for(uint8_t mode : { 1, 2 })
    {
        auto sector = make_sector(mode);
        EXPECT_EQ(ecc_verify(sector), ECCStatus::VALID);
        EXPECT_TRUE(edc_valid(sector));

        // P and Q parity bytes are both checked
        for(uint32_t offset : { 100, 2076, 2248, 2351 })
        {
            auto damaged = sector;
            ((uint8_t *)&damaged)[offset] ^= 0x01;
            EXPECT_EQ(ecc_verify(damaged), ECCStatus::INVALID);
        }
    }
}


// parity checksums of the same sectors come from the table based generator that this code replaced
TEST(ECC, Reference)
{
    auto mode1 = make_sector(1);
    EXPECT_EQ(EDC().update((uint8_t *)&mode1.mode1.ecc, sizeof(mode1.mode1.ecc)).final(), 0xE51CF7C8);

    auto mode2 = make_sector(2);
    EXPECT_EQ(EDC().update((uint8_t *)&mode2.mode2.xa.form1.ecc, sizeof(mode2.mode2.xa.form1.ecc)).final(), 0xFE731A45);
}


// parity bytes solved as erasures over the header are the non-compliant parity
TEST(ECC, NonCompliant)
{
    auto sector = make_sector(2);

    Erasures erasures;
    erasures.fill(0);
    std::fill_n(erasures.begin() + offsetof(Sector, mode2.xa.form1.ecc), sizeof(Sector::ECC), 1);

    ASSERT_TRUE(ecc_correct(sector, erasures, false));
    EXPECT_EQ(ecc_verify(sector), ECCStatus::NON_COMPLIANT);
}


TEST(ECC, CorrectErrors)
{
    for(uint8_t mode : { 1, 2 })
    {
        auto sector = make_sector(mode);

        Erasures erasures;
        erasures.fill(0);

        auto damaged = sector;
        for(uint32_t i = 0; i < 20; ++i)
            damage(damaged, erasures, 16 + i * 117, 1, false);

        ASSERT_TRUE(ecc_correct(damaged, erasures, mode == 2));
        EXPECT_TRUE(sectors_equal(damaged, sector));
    }
}


// a burst puts two errors into every codeword it crosses, which only their known positions can correct
TEST(ECC, CorrectErasures)
{
    const uint32_t burst_offset = 500;
    const uint32_t burst_size = 172;

    auto sector = make_sector(1);

    Erasures erasures;
    erasures.fill(0);

    auto damaged = sector;
    damage(damaged, erasures, burst_offset, burst_size, true);
    auto unflagged = damaged;

    ASSERT_TRUE(ecc_correct(damaged, erasures, false));
    EXPECT_TRUE(sectors_equal(damaged, sector));

    // without the positions the result is either inconsistent or one that EDC rejects
    erasures.fill(0);
    bool consistent = ecc_correct(unflagged, erasures, false);
    EXPECT_FALSE(consistent && edc_valid(unflagged));
}


TEST(ECC, Uncorrectable)
{
    auto sector = make_sector(1);

    Erasures erasures;
    erasures.fill(0);

    auto damaged = sector;
    damage(damaged, erasures, 300, 600, true);
    auto untouched = damaged;

    EXPECT_FALSE(ecc_correct(damaged, erasures, false));
    EXPECT_TRUE(sectors_equal(damaged, untouched));
}
