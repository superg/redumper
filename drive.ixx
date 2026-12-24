module;
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include "throw_line.hh"

export module drive;

import cd.cd;
import cd.subcode;
import offsets;
import scsi.cmd;
import scsi.mmc;
import scsi.sptd;
import utils.animation;
import utils.endian;
import utils.file_io;
import utils.logger;
import utils.misc;
import utils.strings;



namespace gpsxre
{

export struct DriveQuery
{
    std::string vendor_id;
    std::string product_id;
    std::string product_revision_level;
    std::string vendor_specific;
    std::string reserved5;
};

export enum class ReadMethod
{
    BE,
    D8,
};

export enum class SectorOrder
{
    DATA_C2_SUB,
    DATA_SUB_C2,
    DATA_SUB,
    DATA_C2
};

export enum class Type
{
    GENERIC,
    PLEXTOR,
    MTK8A,
    MTK8B,
    MTK8C,
    MTK3,
    MTK2,
    MTK2B
};

export enum class JamlessPlayMode : uint8_t
{
    OFF = 0xDD,
    ON = 0xEE
};

export enum class JamlessPlayPersist : uint8_t
{
    TEMPORARY = 0x00,
    FLASH = 0xFF
};

export struct DriveConfig
{
    std::string vendor_id;
    std::string product_id;
    std::string product_revision_level;
    std::string vendor_specific;
    std::string reserved5;
    int32_t read_offset;
    uint32_t c2_shift;
    int32_t pregap_start;

    ReadMethod read_method;
    SectorOrder sector_order;
    Type type;
};

export struct SectorLayout
{
    uint32_t data_offset;
    uint32_t c2_offset;
    uint32_t subcode_offset;
    uint32_t size;
};


static const std::map<Type, std::string> TYPE_STRING = {
    { Type::GENERIC, "GENERIC" },
    { Type::PLEXTOR, "PLEXTOR" },
    { Type::MTK8A,   "MTK8A"   },
    { Type::MTK8B,   "MTK8B"   },
    { Type::MTK8C,   "MTK8C"   },
    { Type::MTK3,    "MTK3"    },
    { Type::MTK2,    "MTK2"    },
    { Type::MTK2B,   "MTK2B"   }
};


static const std::map<ReadMethod, std::string> READ_METHOD_STRING = {
    { ReadMethod::BE, "BE" },
    { ReadMethod::D8, "D8" }
};


export const std::map<SectorOrder, std::string> SECTOR_ORDER_STRING = {
    { SectorOrder::DATA_C2_SUB, "DATA_C2_SUB" },
    { SectorOrder::DATA_SUB_C2, "DATA_SUB_C2" },
    { SectorOrder::DATA_SUB,    "DATA_SUB"    },
    { SectorOrder::DATA_C2,     "DATA_C2"     }
};


static const DriveConfig DRIVE_CONFIG_GENERIC = { "", "", "", "", "", 0, 0, 0, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC };


// drive strings are normalized (trimmed and exactly one space between words)
// the same normalize operation is performed when detecting the drive and looking up the read offset
// match is performed on the vendor / product / revision level, vendor specific is just for my reference for the drives I own
// the drive is considered good if it supports subcode and C2 error pointers, can read scrambled data sectors, at least 75 sectors of lead-in and at least 75 sectors of lead-out
//
// clang-format off
static const std::vector<DriveConfig> DRIVE_DATABASE =
{
    // PLEXTOR CD
    { "PLEXTOR" , "CD-R PX-W4012A"   , "1.07", "", "",  +98, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  }, // CHECKED
    { "PLEXTOR" , "CD-R PX-W4012S"   , "1.06", "", "",  +98, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  },
    { "PLEXTOR" , "CD-R PX-W4824A"   , "1.07", "", "",  +98, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // CHECKED
    { "PLEXTOR" , "CD-R PX-W5224A"   , "1.04", "", "",  +30, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  }, // CHECKED
    { "PLEXTOR" , "CD-R PREMIUM"     , "1.07", "", "",  +30, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  }, // CHECKED
    { "PLEXTOR" , "CD-R PREMIUM2"    , "1.03", "", "",  +30, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  },
    // PLEXTOR DVD
    { "PLEXTOR" , "DVDR PX-704A"     , "1.11", "", "",  +30, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  },
    { "PLEXTOR" , "DVDR PX-708A"     , "1.12", "", "",  +30, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  }, // CHECKED
    { "PLEXTOR" , "DVDR PX-708A2"    , "1.09", "", "",  +30, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  },
    { "TDK"     , "DVDRW840G"        , "1.12", "", "",  +30, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  }, // donutbruit, PX-708 rebadge
    { "PLEXTOR" , "DVDR PX-712A"     , "1.09", "", "",  +30, 295,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  }, // CHECKED
    { "PLEXTOR" , "DVDR PX-714A"     , "1.09", "", "",  +30, 295,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  },
    { "PLEXTOR" , "DVDR PX-716A"     , "1.11", "", "",  +30, 295,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  }, // CHECKED
    { "PLEXTOR" , "DVDR PX-716AL"    , "1.02", "", "",  +30, 295,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  }, // CHECKED
    { "PLEXTOR" , "DVDR PX-755A"     , "1.08", "", "",  +30, 295,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  }, // CHECKED
    { "PLEXTOR" , "DVDR PX-760A"     , "1.07", "", "",  +30, 295,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  }, // CHECKED
    // MEDIATEK (8Mb/3Mb/2Mb cache)
    { "ATAPI"   , "iHBS112 2"        , "PL06", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // CHECKED: LITE-ON
    { "HL-DT-ST", "BD-RE BU40N"      , "1.00", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8B }, // original or RibShark
    { "ASUS"    , "BW-16D1HT"        , "3.02", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK3  }, // CHECKED: original or RibShark
    { "HL-DT-ST", "BD-RE BH16NS55"   , "1.02", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK3  }, // TheMuso
    { "HL-DT-ST", "BD-RE BP50NB40"   , "1.00", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK3  }, // olofolleola4
    { "Slimtype", "BD E DS4E1S"      , "EA2B", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK2  }, // olofolleola4
    { "Optiarc" , "BD RW BD-5300S"   , "2.03", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "TEAC"    , "BD-W512GSA"       , "PT11", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "ASUS"    , "BW-12B1ST"        , "1.03", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "SONY"    , "BD RW BWU-500S"   , "2.63", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "PLDS"    , "BD-RE DH-8B2SH"   , "SD11", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "hp"      , "BD B DH8B2SHB"    , "SHDQ", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "PLEXTOR" , "BD-R PX-B950SA"   , "1.04", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "PLEXTOR" , "BD-R PX-B950UE"   , "1.05", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "PLEXTOR" , "BD-R PX-LB950SA"  , "1.04", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "PLEXTOR" , "BD-R PX-LB950UE"  , "1.05", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "HP"      , "BD Writer bd335e" , "YH23", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "HP"      , "BD Writer bd335i" , "QH21", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "ATAPI"   , "eHBU212 2"        , "ZL06", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "ATAPI"   , "iHBS212 2"        , "HL05", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "ATAPI"   , "iHBS312 2"        , "PL17", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8A }, // olofolleola4
    { "HL-DT-ST", "BD-RE WH14NS40"   , "1.03", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8C }, // Lugamo
    { "hp",       "BD-RE BH40N"      , "B7C6", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8C }, // TonyLizard
    { "HL-DT-ST", "BD-RE BH16NS40"   , "1.03", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8C }, // breversa
    { "BUFFALO" , "Optical Drive"    , "1.00", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8B }, // Low_Plankton_3329
    { "HL-DT-ST", "BD-RE WH16NS48"   , "1.D3", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK8C }, // scsi-wuzzy
    { "HL-DT-ST", "BD-RE BP55EB40"   , "1.00", "", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::MTK2B }, // AngelDevIndie
    // PATCHED
    { "TSSTcorp", "DVD-ROM TS-H353C" , "ZZ00", ""                    , "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // MoriGM
    { "HL-DT-ST", "DVD-ROM DH41N"    , "ZZ00", ""                    , "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // MoriGM
    { "PLDS"    , "DVD-ROM DH-16D5S" , "ZZ00", "2025-06-18 15:03 Fen", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // MoriGM
    { "ATAPI"   , "DVD D DH16D2S"    , "GD0D", "2007/06/04 17:00"    , "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // wakasio
    { "hp"      , "DVD RW AD-7290H5" , "SE02", ""                    , "",  +48,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // seri
    { "Optiarc" , "DVD RW AD-7173A"  , "1-04", "seri-v1    BT-LIGGY" , "",  +48,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // seri
    { "NEC"     , "DVD_RW ND-3520AW" , "3.07", "seri-01 BT-LIGGY"    , "",  +48,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // seri
    { "Optiarc" , "DVD RW AD-7250H"  , "1.D3", "seri-01 BT-LIGGY"    , "",  +48,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // seri
    { "NEC"     , "DVD_RW ND-4551A"  , "1-09", "seri-01 BT-LIGGY"    , "",  +48,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // seri
    { "Optiarc" , "DVD RW AD-5280S"  , "1.01", "seri-01 BT-LIGGY"    , "",  +48,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // seri
    { "Optiarc" , "DVD RW AD-7590A"  , "1.V1", "seri-01 BT-LIGGY"    , "",  +48,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // seri
    { "SONY"    , "DVD RW DRU-875S"  , "1.61", "seri-01 BT-LIGGY"    , "",  +48,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // seri
    { "Optiarc" , "DVD RW AD-7203A"  , "1.09", "seri-01 BT-LIGGY"    , "",  +48,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // seri
    { "Optiarc" , "DVD RW AD-5240S"  , "1.03", "seri-01 BT-LIGGY"    , "",  +48,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // seri
    { "Optiarc" , "DVD RW AD-7910A"  , "1.D1", "seri-01 BT-LIGGY"    , "",  +48,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // seri
    // PATCHED PLEXTOR
    { "PLEXTOR" , "CD-R PX-S88T"     , "G106", ""                    , "",  +98, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  },
    { "PLEXTOR" , "CD-R PX-W1610A"   , "G105", ""                    , "", +687, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  }, // CHECKED: D8 with subcode reads one sector earlier than without
    { "PLEXTOR" , "CD-R PX-W2410A"   , "G104", ""                    , "", +686, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  }, // D8 with subcode reads one sector earlier than without
    { "PLEXTOR" , "CD-R PX-W4824A"   , "G107", ""                    , "",  +98, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  },
    { "PLEXTOR" , "CD-R PX-W5224A"   , "G104", ""                    , "",  +30, 294,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  },
    { "PLEXTOR" , "DVDR PX-755A"     , "G108", ""                    , "",  +30, 295,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  },
    { "PLEXTOR" , "DVDR PX-760A"     , "G107", ""                    , "",  +30, 295,  -75, ReadMethod::D8, SectorOrder::DATA_C2_SUB, Type::PLEXTOR  },
    // PATCHED KREON
    { "TSSTcorp", "DVD-ROM SH-D163B" , "ZZ01", "KREON V1.00.........", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // MoriGM
    { "TSSTcorp", "DVD-ROM SH-D163A" , "DC02", "KREON V1.00.........", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_SUB_C2, Type::GENERIC  }, // MoriGM
    { "TSSTcorp", "DVD-ROM SH-D162D" , "ZZ01", "KREON V1.00.........", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // MoriGM
    { "TSSTcorp", "DVD-ROM SH-D162C" , "DC02", "KREON V1.00.........", "",   +6,   0, -135, ReadMethod::BE, SectorOrder::DATA_SUB_C2, Type::GENERIC  }, // MoriGM

    // RECOMMENDED (GOOD) DRIVES ABOVE THIS LINE
    DRIVE_CONFIG_GENERIC,
    // GENERIC (BAD) DRIVES BELOW THIS LINE
    
    // PLEXTOR
    { "PLEXTOR" , "CD-R PX-S88T"     , "1.06", "", "",  +98, 294,  -75, ReadMethod::D8, SectorOrder::DATA_SUB   , Type::GENERIC  }, // CHECKED
    { "PLEXTOR" , "CD-R PX-320A"     , "1.06", "", "", +686, 294,  -75, ReadMethod::D8, SectorOrder::DATA_SUB   , Type::PLEXTOR  }, // CHECKED, D8 with subcode reads one sector earlier than without
    { "PLEXTOR" , "CD-R PX-R412C"    , ""    , "", "", +355, 294,  -75, ReadMethod::D8, SectorOrder::DATA_SUB   , Type::PLEXTOR  },
    { "PLEXTOR" , "CD-R PX-R820T"    , ""    , "", "", +355, 294,  -75, ReadMethod::D8, SectorOrder::DATA_SUB   , Type::PLEXTOR  }, // TODO: measure, D8 with subcode may read one sample earlier
    { "PLEXTOR" , "CD-R PX-W1210A"   , ""    , "", "", +687, 294,  -75, ReadMethod::D8, SectorOrder::DATA_SUB   , Type::PLEXTOR  }, // D8 with subcode reads one sector earlier than without
    { "PLEXTOR" , "CD-R PX-W1210S"   , ""    , "", "", +686, 294,  -75, ReadMethod::D8, SectorOrder::DATA_SUB   , Type::PLEXTOR  }, // D8 with subcode reads one sector earlier than without
    { "PLEXTOR" , "CD-R PX-W124TS"   , ""    , "", "", +943, 294,  -75, ReadMethod::D8, SectorOrder::DATA_SUB   , Type::PLEXTOR  }, // TODO: measure, D8 with subcode may read one sample earlier
    { "PLEXTOR" , "CD-R PX-W1610A"   , "1.05", "", "", +687, 294,  -75, ReadMethod::D8, SectorOrder::DATA_SUB   , Type::PLEXTOR  }, // D8 with subcode reads one sector earlier than without
    { "PLEXTOR" , "CD-R PX-W2410A"   , "1.04", "", "", +686, 294,  -75, ReadMethod::D8, SectorOrder::DATA_SUB   , Type::PLEXTOR  }, // CHECKED, D8 with subcode reads one sector earlier than without
    { "PLEXTOR" , "CD-R PX-W4220T"   , ""    , "", "", +355, 294,  -75, ReadMethod::D8, SectorOrder::DATA_SUB   , Type::PLEXTOR  },
    { "PLEXTOR" , "CD-R PX-W8220T"   , ""    , "", "", +355, 294,  -75, ReadMethod::D8, SectorOrder::DATA_SUB   , Type::PLEXTOR  }, // TODO: measure, D8 with subcode may read one sample earlier
    { "PLEXTOR" , "CD-R PX-W8432T"   , ""    , "", "", +355, 294,  -75, ReadMethod::D8, SectorOrder::DATA_SUB   , Type::PLEXTOR  },
    // OTHER
    { "ASUS"    , "BW-12B1LT"        , "1.03", "", "",    +6,  0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // experimental MT1939 OmniDrive; layout is probed with C0
    { "ASUS"    , "SDRW-08D2S-U"     , "A812", "", "",    +6,  0,    0, ReadMethod::BE, SectorOrder::DATA_SUB_C2, Type::GENERIC  }, // internal model: LG GP75N
    { "ASUS"    , "SDRW-08D2S-U"     , "B901", "", "",    +6,  0, -135, ReadMethod::BE, SectorOrder::DATA_SUB_C2, Type::GENERIC  }, // internal model: DU-8A6NH11B
    { "ASUS"    , "SDRW-08U9M-U"     , "A112", "", "",    +6,  0, -135, ReadMethod::BE, SectorOrder::DATA_SUB_C2, Type::GENERIC  },
    { "Lite-On" , "LTN483S 48x Max"  , "PD03", "", "", -1164,  0,    0, ReadMethod::BE, SectorOrder::DATA_C2    , Type::GENERIC  },
    { "hp"      , "DVD-ROM TS-H353C" , "H410", "", "",    +6,  0,    0, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // scrambled
    { "TSSTcorp", "DVD-ROM TS-H352C" , "DE02", "", "",    +6,  0,    0, ReadMethod::BE, SectorOrder::DATA_SUB   , Type::GENERIC  }, // supports C2 only on data
    { "PIONEER" , "BD-RW BDR-209D"   , "1.10", "", "",  +667,  0,    0, ReadMethod::BE, SectorOrder::DATA_SUB   , Type::GENERIC  }, // BE_CDDA unscrambles data sectors
    { "HL-DT-ST", "BD-RE WH16NS40"   , "1.05", "", "",    +6,  0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // scrambled
    { "HL-DT-ST", "BD-RE WH16NS60"   , "1.02", "", "",    +6,  0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // scrambled
    { "HL-DT-ST", "DVD+-RW GH50N"    , "B103", "", "",  +667,  0, -135, ReadMethod::BE, SectorOrder::DATA_SUB   , Type::GENERIC  },
    { "HL-DT-ST", "DVDRAM SP80NB60"  , "PD00", "", "",    +6,  0,    0, ReadMethod::BE, SectorOrder::DATA_SUB_C2, Type::GENERIC  },
    { "HL-DT-ST", "DVDRAM GP57ES40"  , "RF01", "", "",    +6,  0,    0, ReadMethod::BE, SectorOrder::DATA_SUB_C2, Type::GENERIC  },
    { "CREATIVE", "CD5233E-N"        , "0.20", "", "",   +12,  0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  },
    { "PLEXTOR" , "DVDR PX-740A"     , "1.02", "", "",  +618,  0, -135, ReadMethod::BE, SectorOrder::DATA_SUB   , Type::GENERIC  }, // doesn't stop on lead-out but always returns same sector
    { "PLEXTOR" , "DVDR PX-L890SA"   , "1.07", "", "",    +6,  0, -135, ReadMethod::BE, SectorOrder::DATA_SUB_C2, Type::GENERIC  }, // scrambled
    { "HL-DT-ST", "DVDRAM GH24NSC0"  , "LY00", "", "",    +6,  0, -135, ReadMethod::BE, SectorOrder::DATA_SUB_C2, Type::GENERIC  }, // scrambled
    { "LITE-ON" , "DVD SOHD-167T"    , "9S1B", "", "",   +12,  0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  },
    { "QPS"     , "CD-W524E"         , "1.5A", "", "",  +685,  0, -135, ReadMethod::BE, SectorOrder::DATA_C2_SUB, Type::GENERIC  }, // TEAC
    { "ASUS"    , "DRW-24D5MT"       , "1.00", "", "",    +6,  0, -135, ReadMethod::BE, SectorOrder::DATA_SUB_C2, Type::GENERIC  }, // Silent
};
// clang-format on


// AccurateRip database provides already "processed" drive offsets e.g.
// the drive offset number has to be added to the data read start in order to get it corrected
// (positive offset means that data has to be shifted left, negative - right)
std::optional<int32_t> drive_get_read_offset(std::string_view vendor_id, std::string_view product_id)
{
    auto it = std::find_if(std::begin(DRIVE_READ_OFFSETS), std::end(DRIVE_READ_OFFSETS), [&](const DriveReadOffset &entry) { return entry.vendor_id == vendor_id && entry.product_id == product_id; });

    return it == std::end(DRIVE_READ_OFFSETS) ? std::nullopt : std::make_optional(it->offset);
}


std::vector<DriveConfig> drive_find_in_database(std::string_view vendor_id, std::string_view product_id, std::string_view product_revision_level, std::string_view vendor_specific)
{
    std::vector<DriveConfig> drives;

    std::copy_if(DRIVE_DATABASE.begin(), DRIVE_DATABASE.end(), std::back_inserter(drives),
        [&](const auto &d)
        {
            return d.vendor_id == vendor_id && d.product_id == product_id && (d.product_revision_level.empty() || d.product_revision_level == product_revision_level)
                && (d.vendor_specific.empty() || d.vendor_specific == vendor_specific);
        });

    return drives;
}


export bool drive_is_recommended(std::string_view vendor_id, std::string_view product_id, std::string_view product_revision_level, std::string_view vendor_specific)
{
    auto end = std::find_if(DRIVE_DATABASE.begin(), DRIVE_DATABASE.end(), [](const auto &d) { return d.vendor_id.empty() && d.product_id.empty(); });
    auto it = std::find_if(DRIVE_DATABASE.begin(), end,
        [&](const auto &d)
        {
            return d.vendor_id == vendor_id && d.product_id == product_id && (d.product_revision_level.empty() || d.product_revision_level == product_revision_level)
                && (d.vendor_specific.empty() || d.vendor_specific == vendor_specific);
        });

    return it != end;
}


std::string normalize_vendor_string(const std::string &s)
{
    std::string ns = normalize_string(s);
    size_t first = ns.find_first_not_of('_');
    if(first == std::string::npos)
        return "";
    size_t last = ns.find_last_not_of('_');
    return ns.substr(first, last - first + 1);
}


export DriveQuery cmd_drive_query(SPTD &sptd)
{
    DriveQuery drive_query;

    INQUIRY_StandardData inquiry_data;
    auto status = cmd_inquiry(sptd, (uint8_t *)&inquiry_data, sizeof(inquiry_data), INQUIRY_VPDPageCode::SUPPORTED_PAGES, false, false);
    if(status.status_code)
        throw_line("unable to query drive info, SCSI ({})", SPTD::StatusMessage(status));

    drive_query.vendor_id = normalize_vendor_string(std::string((char *)inquiry_data.vendor_id, sizeof(inquiry_data.vendor_id)));
    drive_query.product_id = normalize_string(std::string((char *)inquiry_data.product_id, sizeof(inquiry_data.product_id)));
    drive_query.product_revision_level = normalize_string(std::string((char *)inquiry_data.product_revision_level, sizeof(inquiry_data.product_revision_level)));
    drive_query.vendor_specific = normalize_string(std::string((char *)inquiry_data.vendor_specific, sizeof(inquiry_data.vendor_specific)));
    drive_query.reserved5 = std::string((char *)inquiry_data.reserved5, sizeof(inquiry_data.reserved5));

    return drive_query;
}


export DriveConfig drive_get_config(const DriveQuery &drive_query)
{
    DriveConfig drive_config = DRIVE_CONFIG_GENERIC;

    auto database_read_offset = drive_get_read_offset(drive_query.vendor_id, drive_query.product_id);
    if(database_read_offset)
        drive_config.read_offset = *database_read_offset;
    else
        LOG("warning: drive read offset not found in the database");

    if(auto drives = drive_find_in_database(drive_query.vendor_id, drive_query.product_id, drive_query.product_revision_level, drive_query.vendor_specific); drives.empty())
    {
        if(drives = drive_find_in_database(drive_query.vendor_id, drive_query.product_id, "", ""); drives.empty())
        {
            LOG("warning: drive not found in the database");
        }
        else
        {
            LOG("warning: unsupported drive firmware");
        }
    }
    else
    {
        if(drives.size() > 1)
            LOG("warning: multiple drives found in the database, using the first one");

        drive_config = drives.front();
    }

    drive_config.vendor_id = drive_query.vendor_id;
    drive_config.product_id = drive_query.product_id;
    drive_config.product_revision_level = drive_query.product_revision_level;
    drive_config.vendor_specific = drive_query.vendor_specific;
    drive_config.reserved5 = drive_query.reserved5;

    return drive_config;
}


export void drive_override_config(DriveConfig &drive_config, const std::string *type, const int *read_offset, const int *c2_shift, const int *pregap_start, const std::string *read_method,
    const std::string *sector_order)
{
    if(type != nullptr)
        drive_config.type = string_to_enum(*type, TYPE_STRING);

    if(read_offset != nullptr)
        drive_config.read_offset = *read_offset;

    if(c2_shift != nullptr)
        drive_config.c2_shift = *c2_shift;

    if(pregap_start != nullptr)
        drive_config.pregap_start = *pregap_start;

    if(read_method != nullptr)
        drive_config.read_method = string_to_enum(*read_method, READ_METHOD_STRING);

    if(sector_order != nullptr)
        drive_config.sector_order = string_to_enum(*sector_order, SECTOR_ORDER_STRING);
}


export std::string drive_info_string(const DriveConfig &drive_config)
{
    return std::format("{} - {} (revision level: {}, vendor specific: {})", drive_config.vendor_id, drive_config.product_id,
        drive_config.product_revision_level.empty() ? "<empty>" : drive_config.product_revision_level, drive_config.vendor_specific.empty() ? "<empty>" : drive_config.vendor_specific);
}


export std::string drive_config_string(const DriveConfig &drive_config)
{
    return std::format("{} (read offset: {:+}, C2 shift: {}, pre-gap start: {:+}, read method: {}, sector order: {})", enum_to_string(drive_config.type, TYPE_STRING), drive_config.read_offset,
        drive_config.c2_shift, drive_config.pregap_start, enum_to_string(drive_config.read_method, READ_METHOD_STRING), enum_to_string(drive_config.sector_order, SECTOR_ORDER_STRING));
}


export void print_drives(bool all)
{
    for(auto const &d : DRIVE_DATABASE)
    {
        if(d.vendor_id.empty() && d.product_id.empty())
        {
            if(all)
                continue;
            else
                break;
        }

        LOG("{}", drive_info_string(d));
    }
}


export SectorLayout sector_order_layout(const SectorOrder &sector_order)
{
    SectorLayout sector_layout;

    switch(sector_order)
    {
    default:
    case SectorOrder::DATA_C2_SUB:
        sector_layout.data_offset = 0;
        sector_layout.c2_offset = sector_layout.data_offset + CD_DATA_SIZE;
        sector_layout.subcode_offset = sector_layout.c2_offset + CD_C2_SIZE;
        sector_layout.size = sector_layout.subcode_offset + CD_SUBCODE_SIZE;
        break;

    case SectorOrder::DATA_SUB_C2:
        sector_layout.data_offset = 0;
        sector_layout.subcode_offset = sector_layout.data_offset + CD_DATA_SIZE;
        sector_layout.c2_offset = sector_layout.subcode_offset + CD_SUBCODE_SIZE;
        sector_layout.size = sector_layout.c2_offset + CD_C2_SIZE;
        break;

    case SectorOrder::DATA_SUB:
        sector_layout.data_offset = 0;
        sector_layout.subcode_offset = sector_layout.data_offset + CD_DATA_SIZE;
        sector_layout.size = sector_layout.subcode_offset + CD_SUBCODE_SIZE;
        sector_layout.c2_offset = CD_RAW_DATA_SIZE;
        break;

    case SectorOrder::DATA_C2:
        sector_layout.data_offset = 0;
        sector_layout.c2_offset = sector_layout.data_offset + CD_DATA_SIZE;
        sector_layout.size = sector_layout.c2_offset + CD_C2_SIZE;
        sector_layout.subcode_offset = CD_RAW_DATA_SIZE;
        break;
    }

    return sector_layout;
}


export bool is_jamless_play_firmware(const DriveConfig &drive_config)
{
    return drive_config.vendor_id == "HL-DT-ST" && (drive_config.product_id.starts_with("DV") || drive_config.product_id.starts_with("BD"));
}


export bool drive_set_jamless_play(SPTD &sptd, JamlessPlayMode mode, JamlessPlayPersist persist)
{
    std::array<uint8_t, 4> response = {};
    uint32_t transferred = 0;
    uint32_t allocation_length = (uint32_t)mode << 16 | (uint32_t)persist << 8;
    auto status = cmd_read_buffer(sptd, response.data(), response.size(), READ_BUFFER_Mode::LG_JAMLESS_PLAY_CONTROL, 0x01, 0, allocation_length);
    if(status.status_code)
        return false;

    std::array<uint8_t, 4> expected_response = mode == JamlessPlayMode::OFF ? std::array<uint8_t, 4>{ 0xDD, 0x00, 0x00, 0x00 } : std::array<uint8_t, 4>{ 0xEE, 0x01, 0x00, 0x00 };
    return response == expected_response;
}


export bool is_kreon_firmware(const DriveConfig &drive_config)
{
    return drive_config.vendor_specific.starts_with("KREON V1.00");
}


export bool is_custom_kreon_firmware(const DriveConfig &drive_config)
{
    return drive_config.product_revision_level == "DC02" || drive_config.product_revision_level == "ZZ01";
}


export std::optional<uint32_t> is_omnidrive_firmware(const DriveConfig &drive_config)
{
    std::optional<uint32_t> version;

    static constexpr std::string_view omnidrive = "OmniDrive";

    if(auto v = omnidrive.length(); drive_config.reserved5.starts_with(omnidrive) && drive_config.reserved5.length() >= v + 3)
    {
        char vvv[] = { drive_config.reserved5[v + 0], drive_config.reserved5[v + 1], drive_config.reserved5[v + 2] };
        version = endian_swap_from_array<uint32_t>(vvv);
    }

    return version;
}


export std::string omnidrive_version_string(uint32_t version)
{
    auto v = (uint8_t *)&version;
    return std::format("v{}.{}.{}", v[2], v[1], v[0]);
}


export uint32_t omnidrive_minimum_version()
{
    return 0x00010004;
}


export std::optional<uint32_t> is_spiraldrive_firmware(const DriveConfig &drive_config)
{
    constexpr std::string_view prefix = "SpiralDrive v";
    if(!drive_config.vendor_specific.starts_with(prefix))
        return std::nullopt;

    auto version = tokenize(drive_config.vendor_specific.substr(prefix.size()), ".", nullptr);
    if(version.size() != 3 || std::count(drive_config.vendor_specific.begin(), drive_config.vendor_specific.end(), '.') != 2)
        return std::nullopt;

    auto major = str_to_uint64(version[0]);
    auto minor = str_to_uint64(version[1]);
    auto patch = str_to_uint64(version[2]);
    if(!major || !minor || !patch || *major > 0xff || *minor > 0xff || *patch > 0xff)
        return std::nullopt;

    return (uint32_t)((*major << 16) | (*minor << 8) | *patch);
}


export std::string spiraldrive_version_string(uint32_t version)
{
    return omnidrive_version_string(version);
}


export uint32_t spiraldrive_minimum_version()
{
    return 0x00010000;
}

}
