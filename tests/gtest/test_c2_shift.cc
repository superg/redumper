#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <vector>

import cd.cd;

using namespace gpsxre;



TEST(C2Shift, FindsShift)
{
    const uint32_t sectors_count = 3;

    // mismatching samples of the first sector, even and odd ones to cover both C2 nibbles
    const std::vector<uint32_t> samples{ 0, 1, 7, 100, 101, 250, 333, 587 };

    for(uint32_t shift : { 0, 1, 294, 295, 588 })
    {
        std::vector<uint8_t> mismatch(CD_DATA_SIZE_SAMPLES);
        std::vector<uint8_t> c2(CD_C2_SIZE * sectors_count);
        for(auto s : samples)
        {
            mismatch[s] = 1;
            c2[s / 2 + shift] |= s % 2 ? 0x02 : 0x40;
        }

        std::vector<uint32_t> hits(CD_C2_SIZE * (sectors_count - 1) + 1);
        c2_shift_count(hits, mismatch, c2);

        auto best = std::max_element(hits.begin(), hits.end());
        EXPECT_EQ(best - hits.begin(), shift);
        EXPECT_EQ(*best, samples.size());
        EXPECT_EQ(std::count(hits.begin(), hits.end(), *best), 1);
    }
}
