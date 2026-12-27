#include <algorithm>
#include <cstdint>
#include <cstring>
#include <gtest/gtest.h>
#include <limits>
#include <map>
#include <string>
#include <vector>

import filesystem.iso9660;
import readers.data_reader;

using namespace gpsxre;



constexpr uint32_t SECTOR_SIZE = 2048;
constexpr uint32_t SECTORS_COUNT = 100;
constexpr uint32_t PATH_TABLE_L_LBA = 19;
constexpr uint32_t PATH_TABLE_M_LBA = 20;
constexpr uint32_t ROOT_LBA = 22;
constexpr uint32_t FILE_LBA = 40;
constexpr uint32_t FILE_SIZE = 54;
constexpr uint32_t PATH_TABLE_SIZE = 10;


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


void put_le(std::vector<uint8_t> &data, uint32_t offset, uint32_t value)
{
    for(uint32_t i = 0; i < sizeof(value); ++i)
        data[offset + i] = (uint8_t)(value >> 8 * i);
}


void put_be(std::vector<uint8_t> &data, uint32_t offset, uint32_t value)
{
    for(uint32_t i = 0; i < sizeof(value); ++i)
        data[offset + i] = (uint8_t)(value >> 8 * (sizeof(value) - 1 - i));
}


// returns the offset after the record
uint32_t put_directory_record(std::vector<uint8_t> &data, uint32_t offset, uint32_t lba, uint32_t size, bool directory, const std::string &name)
{
    uint32_t length = 33 + (uint32_t)name.size() + (name.size() % 2 ? 0 : 1);

    data[offset] = (uint8_t)length;
    put_le(data, offset + 2, lba);
    put_be(data, offset + 6, lba);
    put_le(data, offset + 10, size);
    put_be(data, offset + 14, size);
    data[offset + 25] = directory ? 2 : 0;
    data[offset + 28] = 1;
    data[offset + 31] = 1;
    data[offset + 32] = (uint8_t)name.size();
    memcpy(&data[offset + 33], name.data(), name.size());

    return offset + length;
}


// a volume with one file, the L-type path table is either sound or garbage as on DC-X
void build_volume(MemoryReader &reader, bool path_table_l_valid)
{
    std::vector<uint8_t> pvd(SECTOR_SIZE);
    pvd[0] = 1;
    memcpy(&pvd[1], "CD001", 5);
    pvd[6] = 1;
    put_le(pvd, 80, SECTORS_COUNT);
    put_be(pvd, 84, SECTORS_COUNT);
    pvd[128] = (uint8_t)SECTOR_SIZE;
    pvd[129] = (uint8_t)(SECTOR_SIZE >> 8);
    pvd[130] = (uint8_t)(SECTOR_SIZE >> 8);
    pvd[131] = (uint8_t)SECTOR_SIZE;
    put_le(pvd, 132, PATH_TABLE_SIZE);
    put_be(pvd, 136, PATH_TABLE_SIZE);
    put_le(pvd, 140, PATH_TABLE_L_LBA);
    put_be(pvd, 148, PATH_TABLE_M_LBA);
    put_directory_record(pvd, 156, ROOT_LBA, SECTOR_SIZE, true, std::string(1, '\0'));
    reader.sectors[16] = pvd;

    std::vector<uint8_t> terminator(SECTOR_SIZE);
    terminator[0] = 255;
    memcpy(&terminator[1], "CD001", 5);
    terminator[6] = 1;
    reader.sectors[17] = terminator;

    std::vector<uint8_t> path_table_l(SECTOR_SIZE, 0xAA);
    if(path_table_l_valid)
    {
        std::fill(path_table_l.begin(), path_table_l.end(), 0);
        path_table_l[0] = 1;
        put_le(path_table_l, 2, ROOT_LBA);
        path_table_l[6] = 1;
    }
    reader.sectors[PATH_TABLE_L_LBA] = path_table_l;

    std::vector<uint8_t> path_table_m(SECTOR_SIZE);
    path_table_m[0] = 1;
    put_be(path_table_m, 2, ROOT_LBA);
    path_table_m[7] = 1;
    reader.sectors[PATH_TABLE_M_LBA] = path_table_m;

    std::vector<uint8_t> root(SECTOR_SIZE);
    uint32_t offset = put_directory_record(root, 0, ROOT_LBA, SECTOR_SIZE, true, std::string(1, '\0'));
    offset = put_directory_record(root, offset, ROOT_LBA, SECTOR_SIZE, true, std::string(1, '\1'));
    put_directory_record(root, offset, FILE_LBA, FILE_SIZE, false, "A.BIN;1");
    reader.sectors[ROOT_LBA] = root;
}


void check_volume(bool path_table_l_valid)
{
    MemoryReader reader;
    build_volume(reader, path_table_l_valid);

    auto areas = iso9660::area_map(&reader, SECTORS_COUNT);

    bool directory_found = false;
    bool file_found = false;
    for(auto const &a : areas)
    {
        directory_found = directory_found || a.type == iso9660::Area::Type::DIRECTORY_EXTENT && a.lba == (int32_t)ROOT_LBA && a.name == "/";
        file_found = file_found || a.type == iso9660::Area::Type::FILE_EXTENT && a.lba == (int32_t)FILE_LBA && a.size == FILE_SIZE && a.name == "/A.BIN";
    }

    EXPECT_TRUE(directory_found);
    EXPECT_TRUE(file_found);
}


TEST(ISO9660, AreaMap)
{
    check_volume(true);
}


// the M-type path table stands in for an L-type one that points at garbage (DC-X)
TEST(ISO9660, AreaMapPathTableM)
{
    check_volume(false);
}
