module;
#include <filesystem>
#include <fstream>
#include <string>
#include "utils/throw_line.hh"

export module readers.image_bin_reader;

import cd.cd;
import readers.image_scram_reader;



namespace gpsxre
{

export class Image_BIN_Reader : public Image_SCRAM_Reader
{
public:
    // sectors base is INDEX 01, the pregap in front of it stays out of the sector range
    Image_BIN_Reader(const std::string &image_path, uint32_t pregap)
        : _fs(image_path, std::fstream::in | std::fstream::binary)
    {
        uint32_t sectors_count = std::filesystem::file_size(image_path) / CD_DATA_SIZE;
        if(pregap >= sectors_count)
            throw_line("pregap exceeds track size ({})", std::filesystem::path(image_path).filename().string());

        init(&_fs, (uint64_t)pregap * CD_DATA_SIZE, sectors_count - pregap, false);
    }

private:
    std::fstream _fs;
};

}
