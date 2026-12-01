module;

#include <filesystem>
#include <fstream>
#include <list>
#include <sstream>
#include <string>
#include <utility>
#include "systems/system.hh"
#include "throw_line.hh"

export module info;

import cd.cdrom;
import cd.common;
import common;
import filesystem.iso9660;
import options;
import readers.image_bin_reader;
import readers.image_iso_reader;
import readers.image_raw_reader;
import readers.image_disk_reader;
import readers.data_reader;
import systems.systems;
import utils.hex_bin;
import utils.logger;
import utils.misc;
import utils.strings;



namespace gpsxre
{

export int redumper_info(Context &ctx, Options &options)
{
    int exit_code = 0;

    auto image_prefix = (std::filesystem::path(options.image_path) / options.image_name).string();

    std::list<CueEntry> tracks;
    if(std::filesystem::exists(image_prefix + ".cue"))
    {
        for(auto const &t : cue_get_entries(image_prefix + ".cue"))
            tracks.push_back(CueEntry{ (std::filesystem::path(options.image_path) / t.filename).string(), t.track_type, t.pregap });
    }
    else if(std::filesystem::exists(image_prefix + ".iso"))
    {
        tracks.push_back(CueEntry{ image_prefix + ".iso", TrackType::MODE1_2048, 0 });
    }
    else
        throw_line("image file not found");

    bool separate_nl = false;
    for(auto const &t : tracks)
    {
        std::shared_ptr<DataReader> raw_reader;
        std::shared_ptr<DataReader> form1_reader;
        std::shared_ptr<DataReader> emulated_disk_reader;

        if(track_type_is_data_iso(t.track_type))
            form1_reader = std::make_shared<Image_ISO_Reader>(t.filename);
        else if(track_type_is_data_raw(t.track_type))
        {
            // raw systems cover the whole file, pregap included
            raw_reader = std::make_shared<Image_RAW_Reader>(t.filename);
            form1_reader = std::make_shared<Image_BIN_Reader>(t.filename, t.pregap);
        }

        if(form1_reader)
            emulated_disk_reader = std::make_shared<Image_Disk_Reader>(form1_reader);

        for(auto const &s : Systems::get())
        {
            auto system = s();

            std::shared_ptr<DataReader> reader;
            if(system->getType() == System::Type::ISO)
                reader = form1_reader;
            else if(system->getType() == System::Type::DISK)
                reader = emulated_disk_reader;
            else
                reader = raw_reader;

            if(!reader)
                continue;

            std::stringstream ss;
            system->printInfo(ss, reader.get(), t.filename);

            if(ss.rdbuf()->in_avail())
            {
                if(separate_nl)
                    LOG("");
                separate_nl = true;

                LOG("{} [{}]:", system->getName(), std::filesystem::path(t.filename).filename().string());
                LOG_F("{}", ss.str());
            }
        }
    }

    return exit_code;
}

}
