module;
#include <algorithm>
#include <cstddef>
#include <cstdint>

export module cd.edc;

import cd.cdrom;
import crc.crc;



namespace gpsxre
{

// CRC-32/CD-ROM-EDC
// check value: 0x6EC2EDC4
export typedef CRC<uint32_t, 0x8001801B, 0, 0, true, true, true> EDC;


bool edc_form2(const Sector &sector)
{
    return sector.mode2.xa.sub_header.submode & (uint8_t)CDXAMode::FORM2;
}


// EDC of the bytes that the sector mode and form cover, mode 0 has none
export uint32_t edc_calculate(const Sector &sector)
{
    uint32_t edc = 0;

    if(sector.header.mode == 1)
        edc = EDC().update((const uint8_t *)&sector, offsetof(Sector, mode1.edc)).final();
    else if(sector.header.mode == 2)
    {
        auto edc_offset = edc_form2(sector) ? offsetof(Sector, mode2.xa.form2.edc) : offsetof(Sector, mode2.xa.form1.edc);
        edc = EDC().update((const uint8_t *)&sector.mode2.xa.sub_header, edc_offset - offsetof(Sector, mode2.xa.sub_header)).final();
    }

    return edc;
}


export uint32_t edc_stored(const Sector &sector)
{
    uint32_t edc = 0;

    if(sector.header.mode == 1)
        edc = sector.mode1.edc;
    else if(sector.header.mode == 2)
        edc = edc_form2(sector) ? sector.mode2.xa.form2.edc : sector.mode2.xa.form1.edc;

    return edc;
}


// strict match, a zeroed mode 2 form 2 EDC that the mastering left out is for the caller to accept
export bool edc_valid(const Sector &sector)
{
    return (sector.header.mode == 1 || sector.header.mode == 2) && edc_calculate(sector) == edc_stored(sector);
}

}
