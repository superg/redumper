#include <cstddef>
#include <cstdint>
#include <cstring>
#include <gtest/gtest.h>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

import filesystem.udf;
import readers.data_reader;

using namespace gpsxre;



constexpr uint32_t SECTOR_SIZE = 2048;
constexpr uint32_t PARTITION_START = 262;
constexpr uint32_t FILE_BLOCK = 1000;
constexpr uint32_t FILE_SIZE = 54;


// sectors that were never written read as zeros
class MemoryReader : public DataReader
{
public:
    std::map<int32_t, std::vector<uint8_t>> sectors;

    uint32_t read(uint8_t *data, int32_t lba, uint32_t count, bool form2 = false, bool *form_hint = nullptr) override
    {
        for(uint32_t i = 0; i < count; ++i)
        {
            auto it = sectors.find(lba + (int32_t)i);
            if(it == sectors.end())
                memset(data + i * SECTOR_SIZE, 0, SECTOR_SIZE);
            else
                memcpy(data + i * SECTOR_SIZE, it->second.data(), SECTOR_SIZE);
        }

        return count;
    }

    uint32_t sectorSize(bool form2 = false) override
    {
        return SECTOR_SIZE;
    }

    int32_t sectorsBase() override
    {
        return 0;
    }

    uint32_t sectorsCount() const override
    {
        return std::numeric_limits<uint32_t>::max();
    }

    int32_t sampleOffset(int32_t lba) override
    {
        return 0;
    }
};


void set_tag(uint8_t *data, udf::TagIdentifier identifier)
{
    auto &tag = *(udf::DescriptorTag *)data;
    tag.tag_identifier = identifier;
    tag.tag_checksum = 0;

    uint8_t checksum = 0;
    for(uint32_t i = 0; i < sizeof(udf::DescriptorTag); ++i)
        checksum += data[i];
    tag.tag_checksum = checksum;
}


uint8_t *add_sector(MemoryReader &reader, int32_t lba, udf::TagIdentifier identifier)
{
    auto &sector = reader.sectors[lba];
    sector.assign(SECTOR_SIZE, 0);
    set_tag(sector.data(), identifier);

    return sector.data();
}


uint32_t add_file_identifier(uint8_t *data, uint32_t offset, uint8_t characteristics, uint32_t block, const std::string &name)
{
    auto &fid = *(udf::FileIdentifierDescriptor *)(data + offset);
    fid.file_characteristics = characteristics;
    fid.icb.extent_location.logical_block_number = block;
    fid.length_of_file_identifier = name.empty() ? 0 : name.size() + 1;
    if(!name.empty())
    {
        // 8 bit characters
        fid.implementation_use_and_file_identifier_and_padding[0] = 8;
        memcpy(fid.implementation_use_and_file_identifier_and_padding + 1, name.data(), name.size());
    }
    set_tag(data + offset, udf::TagIdentifier::FILE_IDENTIFIER);

    return (offset + sizeof(udf::FileIdentifierDescriptor) + fid.length_of_file_identifier + 3) / 4 * 4;
}


void add_file_entry(MemoryReader &reader, int32_t lba, udf::FileType type, uint32_t block, uint32_t length)
{
    auto data = add_sector(reader, lba, udf::TagIdentifier::FILE_ENTRY);
    auto &fe = *(udf::FileEntry *)data;
    fe.icb_tag.file_type = type;
    fe.length_of_allocation_descriptors = sizeof(udf::short_ad);

    auto &ad = *(udf::short_ad *)(data + sizeof(udf::FileEntry));
    ad.extent_length = length;
    ad.extent_position = block;
}


// one directory with one file, structures follow the base and the file data does not
void build_volume(MemoryReader &reader, int32_t base)
{
    auto &avdp = *(udf::AnchorVolumeDescriptorPointer *)add_sector(reader, base + 256, udf::TagIdentifier::ANCHOR_POINTER);
    avdp.main_vds.location = 32;
    avdp.main_vds.length = 16 * SECTOR_SIZE;

    auto &pd = *(udf::PartitionDescriptor *)add_sector(reader, base + 32, udf::TagIdentifier::PARTITION);
    pd.partition_starting_location = PARTITION_START;

    auto &lvd = *(udf::LogicalVolumeDescriptor *)add_sector(reader, base + 33, udf::TagIdentifier::LOGICAL);
    auto &fsd_extent = *(udf::long_ad *)lvd.logical_volume_contents_use;
    fsd_extent.extent_length = 2 * SECTOR_SIZE;
    lvd.integrity_sequence_extent.location = 64;
    lvd.integrity_sequence_extent.length = 2 * SECTOR_SIZE;

    add_sector(reader, base + 34, udf::TagIdentifier::TERMINATING);

    add_sector(reader, base + 64, udf::TagIdentifier::LOGICAL_INTEGRITY);
    add_sector(reader, base + 65, udf::TagIdentifier::TERMINATING);

    auto &fsd = *(udf::FileSetDescriptor *)add_sector(reader, base + PARTITION_START, udf::TagIdentifier::FILE_SET);
    fsd.root_directory_icb.extent_location.logical_block_number = 3;
    add_sector(reader, base + PARTITION_START + 1, udf::TagIdentifier::TERMINATING);

    // the parent entry comes first and is not followed
    auto directory = add_sector(reader, base + PARTITION_START + 2, udf::TagIdentifier::FILE_IDENTIFIER);
    uint32_t directory_size = add_file_identifier(directory, 0, 0x08, 3, "");
    directory_size = add_file_identifier(directory, directory_size, 0, 4, "A.BIN");

    add_file_entry(reader, base + PARTITION_START + 3, udf::FileType::DIRECTORY, 2, directory_size);
    add_file_entry(reader, base + PARTITION_START + 4, udf::FileType::UNSPECIFIED, FILE_BLOCK, FILE_SIZE);

    // a copy of an anchor that nothing points to
    add_sector(reader, base + PARTITION_START + 5, udf::TagIdentifier::ANCHOR_POINTER);
}


void check_volume(int32_t base)
{
    MemoryReader reader;
    build_volume(reader, base);

    auto areas = udf::area_map(&reader, base);
    ASSERT_EQ(areas.size(), 9);

    using Type = udf::Area::Type;
    const std::vector<udf::Area> expected = {
        { base + 32,                               Type::DESCRIPTOR_SEQUENCE, 3 * SECTOR_SIZE, ""       },
        { base + 64,                               Type::INTEGRITY_SEQUENCE,  2 * SECTOR_SIZE, ""       },
        { base + 256,                              Type::ANCHOR,              SECTOR_SIZE,     ""       },
        { base + (int32_t)PARTITION_START,         Type::FILE_SET,            2 * SECTOR_SIZE, ""       },
        { base + (int32_t)PARTITION_START + 2,     Type::DIRECTORY_EXTENT,    84,              "/"      },
        { base + (int32_t)PARTITION_START + 3,     Type::FILE_ENTRY,          SECTOR_SIZE,     "/"      },
        { base + (int32_t)PARTITION_START + 4,     Type::FILE_ENTRY,          SECTOR_SIZE,     "/A.BIN" },
        { base + (int32_t)PARTITION_START + 5,     Type::UNREFERENCED,        SECTOR_SIZE,     ""       },
        { (int32_t)(PARTITION_START + FILE_BLOCK), Type::FILE_EXTENT,         FILE_SIZE,       "/A.BIN" }
    };

    // with a base the file data comes before the structures
    for(auto const &e : expected)
    {
        bool found = false;
        for(auto const &a : areas)
            found = found || a.lba == e.lba && a.type == e.type && a.size == e.size && a.name == e.name;
        EXPECT_TRUE(found) << "LBA: " << e.lba << ", type: " << udf::area_type_to_string(e.type);
    }

    for(uint32_t i = 1; i < areas.size(); ++i)
        EXPECT_LE(areas[i - 1].lba, areas[i].lba);

    // the anchor copy after the last file entry still belongs to the metadata
    EXPECT_EQ(udf::metadata_end(areas), base + (int32_t)PARTITION_START + 6);
}


TEST(UDF, AreaMap)
{
    check_volume(0);
}


// a volume moved on the disc (SwapMagic DVD)
TEST(UDF, AreaMapBase)
{
    check_volume(196592);
}


TEST(UDF, AreaMapNoAnchor)
{
    MemoryReader reader;
    auto areas = udf::area_map(&reader, 0);
    EXPECT_TRUE(areas.empty());
    EXPECT_EQ(udf::metadata_end(areas), std::nullopt);
}


TEST(UDF, TagValid)
{
    std::vector<uint8_t> sector(SECTOR_SIZE);
    EXPECT_FALSE(udf::tag_valid(sector));

    set_tag(sector.data(), udf::TagIdentifier::FILE_ENTRY);
    EXPECT_TRUE(udf::tag_valid(sector));

    ++sector[offsetof(udf::DescriptorTag, tag_location)];
    EXPECT_FALSE(udf::tag_valid(sector));
}
