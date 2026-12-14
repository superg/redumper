module;
#include <filesystem>
#include <ostream>
#include <vector>
#include "system.hh"



export module systems.discguard;

import cd.cd;
import cd.common;
import cd.subcode;
import readers.data_reader;
import utils.misc;



namespace gpsxre
{

export class SystemDiscGuard : public System
{
public:
    std::string getName() override
    {
        return "DiscGuard";
    }


    Type getType() override
    {
        return Type::RAW_DATA;
    }


    void printInfo(std::ostream &os, DataReader *data_reader, const std::filesystem::path &track_path) const override
    {
        std::filesystem::path sub_path = track_extract_basename(track_path.string()) + ".subcode";
        if(!std::filesystem::exists(sub_path))
            return;

        std::vector<ChannelP> subp;
        std::vector<ChannelQ> subq;
        subcode_load_subpq(subp, subq, sub_path);
        std::vector<ChannelQ> subq_fixed = subq;
        if(!subcode_correct_subq(subq_fixed.data(), subq_fixed.size()))
            return;

        // subchannel covers the Q MSF range below
        if((int32_t)subq_fixed.size() + LBA_START <= 750)
            return;

        // INDEX 01 00:00:00
        // INDEX 02 00:06:00
        for(int32_t lba = 0; lba < (int32_t)subq_fixed.size() + LBA_START; ++lba)
        {
            auto &Q = subq_fixed[lba - LBA_START];
            if(Q.adr == 1 && bcd_decode(Q.mode1.tno) == 1 && bcd_decode(Q.mode1.point_index) != (lba < 6 * MSF_LIMIT.f ? 1 : 2))
                return;
        }

        // Q MSF seconds are set to 29 in LBA 675-750
        uint32_t msf_matches = 0;
        for(int32_t lba = 675; lba <= 750; ++lba)
        {
            auto &Q = subq_fixed[lba - LBA_START];
            if(Q.adr == 1 && Q.mode1.msf.s == 0x29)
                ++msf_matches;
        }
        if(msf_matches * 2 < 750 - 675 + 1)
            return;

        for(int32_t lba = 675; lba <= 750; ++lba)
            redump_print_subq(os, lba, subq[lba - LBA_START]);
    }
};

}
