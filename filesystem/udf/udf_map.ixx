module;
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

export module filesystem.udf:map;

import :defs;

import cd.cdrom;
import readers.data_reader;
import utils.misc;



namespace gpsxre::udf
{

export struct Area
{
    enum class Type
    {
        ANCHOR,
        DESCRIPTOR_SEQUENCE,
        INTEGRITY_SEQUENCE,
        FILE_SET,
        FILE_ENTRY,
        DIRECTORY_EXTENT,
        FILE_EXTENT,
        UNREFERENCED
    };

    int32_t lba;
    Type type;
    uint32_t size;
    std::string name;
};


const std::map<Area::Type, std::string> AREA_TYPE_STRING = {
    { Area::Type::ANCHOR,              "ANCHOR"              },
    { Area::Type::DESCRIPTOR_SEQUENCE, "DESCRIPTOR_SEQUENCE" },
    { Area::Type::INTEGRITY_SEQUENCE,  "INTEGRITY_SEQUENCE"  },
    { Area::Type::FILE_SET,            "FILE_SET"            },
    { Area::Type::FILE_ENTRY,          "FILE_ENTRY"          },
    { Area::Type::DIRECTORY_EXTENT,    "DIRECTORY_EXTENT"    },
    { Area::Type::FILE_EXTENT,         "FILE_EXTENT"         },
    { Area::Type::UNREFERENCED,        "UNREFERENCED"        }
};


// the upper two bits of an allocation descriptor length hold the extent type
constexpr uint32_t EXTENT_LENGTH_MASK = 0x3FFFFFFF;
constexpr uint32_t EXTENT_TYPE_SHIFT = 30;
constexpr uint32_t EXTENT_TYPE_NOT_ALLOCATED = 2;
constexpr uint32_t EXTENT_TYPE_NEXT = 3;

constexpr uint16_t ALLOCATION_SHORT = 0;
constexpr uint16_t ALLOCATION_LONG = 1;
constexpr uint16_t ALLOCATION_EMBEDDED = 3;
constexpr uint16_t ALLOCATION_MASK = 0x07;

// file identifier descriptors are padded to this size
constexpr uint32_t FILE_IDENTIFIER_ALIGNMENT = 4;

constexpr uint8_t FILE_CHARACTERISTIC_DELETED = 0x04;
constexpr uint8_t FILE_CHARACTERISTIC_PARENT = 0x08;


struct FileEntryData
{
    bool directory;
    // logical block in the partition and length in bytes
    std::vector<std::pair<uint32_t, uint32_t>> extents;
    std::vector<uint8_t> embedded;
};


// the identifier is a known one and the tag checksum matches
export bool tag_valid(std::span<const uint8_t> sector)
{
    if(sector.size() < sizeof(DescriptorTag))
        return false;

    auto const &tag = (const DescriptorTag &)sector[0];

    auto identifier = (uint16_t)tag.tag_identifier;
    if(!(identifier >= (uint16_t)TagIdentifier::PRIMARY && identifier <= (uint16_t)TagIdentifier::LOGICAL_INTEGRITY
           || identifier >= (uint16_t)TagIdentifier::FILE_SET && identifier <= (uint16_t)TagIdentifier::EXTENDED_FILE_ENTRY))
        return false;

    uint8_t checksum = 0;
    for(uint32_t i = 0; i < sizeof(DescriptorTag); ++i)
        if(i != offsetof(DescriptorTag, tag_checksum))
            checksum += sector[i];

    return checksum == tag.tag_checksum;
}


// reads a descriptor sequence up to and including its terminating descriptor
std::vector<std::vector<uint8_t>> read_sequence(DataReader *data_reader, int32_t lba, uint32_t length)
{
    std::vector<std::vector<uint8_t>> descriptors;

    bool complete = false;
    for(uint32_t i = 0; i < scale_up(length, FORM1_DATA_SIZE) && !complete; ++i)
    {
        std::vector<uint8_t> sector(FORM1_DATA_SIZE);
        if(data_reader->read(sector.data(), lba + (int32_t)i, 1) == 1 && tag_valid(sector))
        {
            complete = ((const DescriptorTag &)sector[0]).tag_identifier == TagIdentifier::TERMINATING;
            descriptors.push_back(sector);
        }
        else
            complete = true;
    }

    return descriptors;
}


const std::vector<uint8_t> *find_descriptor(const std::vector<std::vector<uint8_t>> &sequence, TagIdentifier identifier)
{
    auto it = std::find_if(sequence.begin(), sequence.end(), [identifier](const auto &sector) { return ((const DescriptorTag &)sector[0]).tag_identifier == identifier; });

    return it == sequence.end() ? nullptr : &*it;
}


// OSTA compressed unicode, a character outside of 8 bits becomes a question mark
std::string decode_identifier(std::span<const uint8_t> identifier)
{
    std::string name;

    if(!identifier.empty())
    {
        uint32_t width = identifier[0] == 16 ? 2 : 1;
        for(uint32_t i = 1; i + width <= identifier.size(); i += width)
            name += width == 2 && identifier[i] ? '?' : (char)identifier[i + width - 1];
    }

    return name;
}


std::optional<FileEntryData> parse_file_entry(std::span<const uint8_t> sector)
{
    std::optional<FileEntryData> data;

    auto const &tag = (const DescriptorTag &)sector[0];

    uint32_t descriptors_offset = 0;
    uint32_t descriptors_length = 0;
    icbtag icb_tag;
    if(tag.tag_identifier == TagIdentifier::FILE_ENTRY)
    {
        auto const &fe = (const FileEntry &)sector[0];
        icb_tag = fe.icb_tag;
        descriptors_offset = sizeof(FileEntry) + fe.length_of_extended_attributes;
        descriptors_length = fe.length_of_allocation_descriptors;
    }
    else if(tag.tag_identifier == TagIdentifier::EXTENDED_FILE_ENTRY)
    {
        auto const &fe = (const ExtendedFileEntry &)sector[0];
        icb_tag = fe.icb_tag;
        descriptors_offset = sizeof(ExtendedFileEntry) + fe.length_of_extended_attributes;
        descriptors_length = fe.length_of_allocation_descriptors;
    }
    else
        return data;

    if((uint64_t)descriptors_offset + descriptors_length > sector.size())
        return data;

    FileEntryData d;
    d.directory = icb_tag.file_type == FileType::DIRECTORY;

    auto descriptors = sector.subspan(descriptors_offset, descriptors_length);
    uint16_t allocation = icb_tag.flags & ALLOCATION_MASK;
    if(allocation == ALLOCATION_EMBEDDED)
        d.embedded.assign(descriptors.begin(), descriptors.end());
    else if(allocation == ALLOCATION_SHORT || allocation == ALLOCATION_LONG)
    {
        uint32_t descriptor_size = allocation == ALLOCATION_SHORT ? sizeof(short_ad) : sizeof(long_ad);

        // shortcut: a continuation of the allocation descriptors in another block ends the list, follow it when a disc has one
        bool complete = false;
        for(uint32_t i = 0; i + descriptor_size <= descriptors.size() && !complete; i += descriptor_size)
        {
            uint32_t extent_length;
            uint32_t block;
            uint16_t partition = 0;
            if(allocation == ALLOCATION_SHORT)
            {
                auto const &ad = (const short_ad &)descriptors[i];
                extent_length = ad.extent_length;
                block = ad.extent_position;
            }
            else
            {
                auto const &ad = (const long_ad &)descriptors[i];
                extent_length = ad.extent_length;
                block = ad.extent_location.logical_block_number;
                partition = ad.extent_location.partition_reference_number;
            }

            uint32_t type = extent_length >> EXTENT_TYPE_SHIFT;
            uint32_t length = extent_length & EXTENT_LENGTH_MASK;
            if(!length || type == EXTENT_TYPE_NEXT)
                complete = true;
            else if(type != EXTENT_TYPE_NOT_ALLOCATED && !partition)
                d.extents.emplace_back(block, length);
        }
    }

    data = d;

    return data;
}


void map_entry(std::vector<Area> &areas, std::set<uint32_t> &visited, DataReader *data_reader, int32_t base, uint32_t partition_start, uint32_t block, const std::string &path)
{
    // a malformed directory can point back at one of its parents
    if(!visited.insert(block).second)
        return;

    int32_t lba = base + (int32_t)(partition_start + block);
    std::vector<uint8_t> sector(FORM1_DATA_SIZE);
    if(data_reader->read(sector.data(), lba, 1) != 1 || !tag_valid(sector))
        return;

    auto entry = parse_file_entry(sector);
    if(!entry)
        return;

    std::string name(path.empty() ? "/" : path);
    areas.push_back(Area{ lba, Area::Type::FILE_ENTRY, FORM1_DATA_SIZE, name });

    std::vector<uint8_t> directory(entry->embedded);
    for(auto const &e : entry->extents)
    {
        // structures follow the volume base, file data does not
        int32_t extent_lba = (entry->directory ? base : 0) + (int32_t)(partition_start + e.first);
        areas.push_back(Area{ extent_lba, entry->directory ? Area::Type::DIRECTORY_EXTENT : Area::Type::FILE_EXTENT, e.second, name });

        if(entry->directory)
        {
            uint32_t sectors_count = scale_up(e.second, FORM1_DATA_SIZE);
            std::vector<uint8_t> data(sectors_count * FORM1_DATA_SIZE);
            if(data_reader->read(data.data(), extent_lba, sectors_count) == sectors_count)
                directory.insert(directory.end(), data.begin(), data.begin() + e.second);
        }
    }

    if(!entry->directory)
        return;

    bool complete = false;
    for(uint32_t offset = 0; offset + sizeof(FileIdentifierDescriptor) <= directory.size() && !complete;)
    {
        auto const &fid = (const FileIdentifierDescriptor &)directory[offset];

        uint32_t identifier_offset = offset + sizeof(FileIdentifierDescriptor) + fid.length_of_implementation_use;
        if(fid.descriptor_tag.tag_identifier != TagIdentifier::FILE_IDENTIFIER || identifier_offset + fid.length_of_file_identifier > directory.size())
            complete = true;
        else
        {
            if(!(fid.file_characteristics & (FILE_CHARACTERISTIC_DELETED | FILE_CHARACTERISTIC_PARENT)) && !fid.icb.extent_location.partition_reference_number)
            {
                auto identifier = std::span<const uint8_t>(directory).subspan(identifier_offset, fid.length_of_file_identifier);
                map_entry(areas, visited, data_reader, base, partition_start, fid.icb.extent_location.logical_block_number, path + "/" + decode_identifier(identifier));
            }

            offset = round_up(identifier_offset + fid.length_of_file_identifier, FILE_IDENTIFIER_ALIGNMENT);
        }
    }
}


// the end of the structures in the map, file data is not a structure
export std::optional<int32_t> metadata_end(const std::vector<Area> &areas)
{
    std::optional<int32_t> end;

    for(auto const &a : areas)
        if(a.type != Area::Type::FILE_EXTENT)
            end = std::max(end.value_or(a.lba), a.lba + (int32_t)scale_up(a.size, FORM1_DATA_SIZE));

    return end;
}


// maps the UDF structures of a volume, base is the LBA of the volume start and applies to structures only,
// a volume that was moved on the disc keeps its file data where it was
export std::vector<Area> area_map(DataReader *data_reader, int32_t base)
{
    std::vector<Area> areas;

    std::vector<uint8_t> sector(FORM1_DATA_SIZE);
    int32_t anchor_lba = base + (int32_t)AVDP_PRIMARY_LBA;
    if(data_reader->read(sector.data(), anchor_lba, 1) != 1 || !tag_valid(sector))
        return areas;

    auto avdp = (const AnchorVolumeDescriptorPointer &)sector[0];
    if(avdp.descriptor_tag.tag_identifier != TagIdentifier::ANCHOR_POINTER)
        return areas;

    areas.push_back(Area{ anchor_lba, Area::Type::ANCHOR, FORM1_DATA_SIZE, "" });

    auto main_sequence = read_sequence(data_reader, base + (int32_t)avdp.main_vds.location, avdp.main_vds.length);
    if(!main_sequence.empty())
        areas.push_back(Area{ base + (int32_t)avdp.main_vds.location, Area::Type::DESCRIPTOR_SEQUENCE, (uint32_t)main_sequence.size() * FORM1_DATA_SIZE, "" });

    auto reserve_sequence = read_sequence(data_reader, base + (int32_t)avdp.reserve_vds.location, avdp.reserve_vds.length);
    if(!reserve_sequence.empty())
        areas.push_back(Area{ base + (int32_t)avdp.reserve_vds.location, Area::Type::DESCRIPTOR_SEQUENCE, (uint32_t)reserve_sequence.size() * FORM1_DATA_SIZE, "" });

    auto const &sequence = main_sequence.empty() ? reserve_sequence : main_sequence;

    // shortcut: only the first partition is mapped, add the metadata partition of UDF 2.50 when a disc with one needs a map
    auto pd_sector = find_descriptor(sequence, TagIdentifier::PARTITION);
    auto lvd_sector = find_descriptor(sequence, TagIdentifier::LOGICAL);
    if(pd_sector != nullptr && lvd_sector != nullptr)
    {
        auto const &pd = (const PartitionDescriptor &)(*pd_sector)[0];
        auto const &lvd = (const LogicalVolumeDescriptor &)(*lvd_sector)[0];

        auto integrity_sequence = read_sequence(data_reader, base + (int32_t)lvd.integrity_sequence_extent.location, lvd.integrity_sequence_extent.length);
        if(!integrity_sequence.empty())
            areas.push_back(Area{ base + (int32_t)lvd.integrity_sequence_extent.location, Area::Type::INTEGRITY_SEQUENCE, (uint32_t)integrity_sequence.size() * FORM1_DATA_SIZE, "" });

        long_ad fsd_extent;
        memcpy(&fsd_extent, lvd.logical_volume_contents_use, sizeof(fsd_extent));
        if(!fsd_extent.extent_location.partition_reference_number)
        {
            int32_t fsd_lba = base + (int32_t)(pd.partition_starting_location + fsd_extent.extent_location.logical_block_number);
            auto fsd_sequence = read_sequence(data_reader, fsd_lba, fsd_extent.extent_length & EXTENT_LENGTH_MASK);
            if(!fsd_sequence.empty() && ((const DescriptorTag &)fsd_sequence.front()[0]).tag_identifier == TagIdentifier::FILE_SET)
            {
                areas.push_back(Area{ fsd_lba, Area::Type::FILE_SET, (uint32_t)fsd_sequence.size() * FORM1_DATA_SIZE, "" });

                auto const &fsd = (const FileSetDescriptor &)fsd_sequence.front()[0];
                if(!fsd.root_directory_icb.extent_location.partition_reference_number)
                {
                    std::set<uint32_t> visited;
                    map_entry(areas, visited, data_reader, base, pd.partition_starting_location, fsd.root_directory_icb.extent_location.logical_block_number, "");
                }
            }
        }
    }

    // the sectors right after the structures that still carry a descriptor tag, such as a copy of an anchor that nothing points to
    if(auto end = metadata_end(areas); end)
    {
        for(int32_t lba = *end; data_reader->read(sector.data(), lba, 1) == 1 && tag_valid(sector); ++lba)
            areas.push_back(Area{ lba, Area::Type::UNREFERENCED, FORM1_DATA_SIZE, "" });
    }

    std::stable_sort(areas.begin(), areas.end(), [](const Area &a, const Area &b) { return a.lba < b.lba; });

    return areas;
}


// see the note at iso9660::area_type_to_string
export std::string area_type_to_string(Area::Type value)
{
    return enum_to_string(value, AREA_TYPE_STRING);
}

}
