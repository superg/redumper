module;
#include <cstdlib>
#include <filesystem>
#include <ostream>
#include <string>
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

        // subQ has index 02 from LBA 450-525
        uint32_t index2_matches = 0;
        for(int32_t lba = 450; lba <= 525; ++lba)
        {
            auto &Q = subq_fixed[lba - LBA_START];
            if(Q.adr == 1 && bcd_decode(Q.mode1.tno) == 1 && bcd_decode(Q.mode1.point_index) == 2)
                ++index2_matches;
        }
        if(index2_matches * 2 < 525 - 450 + 1)
            return;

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

        // get current track number
        uint32_t track_number = 1;
        std::string track_name = track_path.string();
        if(auto pos = track_name.find(" (Track "); pos != std::string::npos)
            track_number = std::strtoul(track_name.c_str() + pos + 8, nullptr, 10);

        for(int32_t lba = 675; lba <= 750; ++lba)
        {
            // print subQ from current track only
            auto &Q = subq_fixed[lba - LBA_START];
            if(Q.adr == 1 && bcd_decode(Q.mode1.tno) == track_number)
                redump_print_subq(os, lba, subq[lba - LBA_START]);
        }
    }
};

}
