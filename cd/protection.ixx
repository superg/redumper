module;
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "throw_line.hh"

export module cd.protection;

import cd.cd;
import cd.cdrom;
import cd.common;
import cd.subcode;
import cd.toc;
import common;
import filesystem.iso9660;
import filesystem.udf;
import options;
import readers.data_reader;
import readers.image_iso_reader;
import readers.image_scram_reader;
import utils.file_io;
import utils.logger;
import utils.misc;
import utils.strings;
import utils.win32;



namespace gpsxre
{

// ring protection found by its filesystem signature
export struct Ring
{
    std::string name;
    // LBA [start, end)
    std::vector<std::pair<int32_t, int32_t>> ranges;
    // the first range starts inside unreadable sectors and the sector at its start cannot be located
    bool open_start;
    // the last range runs to the end of the disc and the sector at its end cannot be located
    bool open_end;
    // nothing but rings and filler follows the filesystem, the track ends at the volume end
    bool trim;
    // the data tracks of the sessions before the filesystem are filler with rings and no filesystem, never combined with an open start
    bool tracks_before;
    // base of a second volume that the ranges go by
    std::optional<int32_t> second_volume;
};


std::vector<iso9660::Area>::const_iterator find_file_extent(const std::vector<iso9660::Area> &area_map, const std::string &name)
{
    return std::find_if(area_map.begin(), area_map.end(), [&name](const auto &area) { return area.type == iso9660::Area::Type::FILE_EXTENT && area.name == name; });
}


// a dummy file of noise with a ring inside, 16 MiB long and named by eight hex digits
bool ring_dummy_file(const iso9660::Area &area)
{
    constexpr std::string_view EXTENSION = ".FIL";
    constexpr uint32_t NAME_LENGTH = 8;
    constexpr uint32_t DUMMY_SIZE = 0x1000000;

    return area.type == iso9660::Area::Type::FILE_EXTENT && area.size == DUMMY_SIZE && area.name.size() == 1 + NAME_LENGTH + EXTENSION.size() && area.name.front() == '/'
        && area.name.ends_with(EXTENSION) && std::all_of(area.name.begin() + 1, area.name.begin() + 1 + NAME_LENGTH, [](char c) { return c >= '0' && c <= '9' || c >= 'A' && c <= 'F'; });
}


// SwapMagic (Datel based), the files of the original are listed but zeroed, the first ring is inside a dummy file as on Datel discs
// and the other rings are in the filler after the volume end, where nothing marks them
bool ring_swapmagic(Ring &r, DataReader *data_reader, const std::vector<iso9660::Area> &area_map)
{
    auto big_it = find_file_extent(area_map, "/BIG.DAT");
    auto sio2_it = find_file_extent(area_map, "/SIO2.COD");
    auto volume_end_it = std::find_if(area_map.begin(), area_map.end(), [](const auto &area) { return area.type == iso9660::Area::Type::VOLUME_END_MARKER; });
    auto space_end_it = std::find_if(area_map.begin(), area_map.end(), [](const auto &area) { return area.type == iso9660::Area::Type::SPACE_END_MARKER; });

    std::vector<uint8_t> data(FORM1_DATA_SIZE);
    if(big_it == area_map.end() || sio2_it == area_map.end() || volume_end_it == area_map.end() || space_end_it == area_map.end() || data_reader->read(data.data(), sio2_it->lba, 1) != 1
        || !std::all_of(data.begin(), data.end(), [](uint8_t b) { return !b; }))
        return false;

    r.name = "PS2/SwapMagic Ring";
    r.ranges.emplace_back(big_it->lba, big_it->lba + scale_up(big_it->size, FORM1_DATA_SIZE));
    r.ranges.emplace_back(volume_end_it->lba, space_end_it->lba);
    r.open_start = true;
    r.open_end = true;
    r.trim = true;

    return true;
}


// true when the file holds the text, unreadable sectors count as zeros
bool file_contains(DataReader *data_reader, const iso9660::Area &file, std::string_view text)
{
    uint32_t sectors_count = scale_up(file.size, FORM1_DATA_SIZE);
    std::vector<uint8_t> data(sectors_count * FORM1_DATA_SIZE);
    for(uint32_t i = 0; i < sectors_count; ++i)
        data_reader->read(&data[i * FORM1_DATA_SIZE], file.lba + i, 1);

    return std::search(data.begin(), data.end(), text.begin(), text.end()) != data.end();
}


// the only place that knows ring signatures, the drive and the image callers locate the returned ranges on their own
export std::optional<Ring> detect_ring(DataReader *data_reader, const std::vector<iso9660::Area> &area_map)
{
    std::optional<Ring> ring;

    iso9660::PrimaryVolumeDescriptor pvd;
    if(!iso9660::Browser::findDescriptor((iso9660::VolumeDescriptor &)pvd, data_reader, iso9660::VolumeDescriptorType::PRIMARY))
        return ring;

    auto volume_identifier = iso9660::identifier_to_string(pvd.volume_identifier);

    Ring r;
    r.open_start = false;
    r.open_end = false;
    r.trim = false;
    r.tracks_before = false;

    // Datel V2 (Crazy Taxi based), SwapMagic PAL 3.8 shares the volume identifier
    if(volume_identifier == "CRAZY_TAXI")
    {
        ring_swapmagic(r, data_reader, area_map);

        for(uint32_t i = 0; i + 1 < area_map.size() && r.ranges.empty(); ++i)
        {
            if(area_map[i].type != iso9660::Area::Type::DIRECTORY_EXTENT || area_map[i + 1].type != iso9660::Area::Type::FILE_EXTENT)
                continue;

            int32_t lba_start = area_map[i].lba + scale_up(area_map[i].size, FORM1_DATA_SIZE);
            int32_t lba_end = area_map[i + 1].lba;
            if(lba_start < lba_end)
            {
                r.name = "PS2/Datel Ring";
                r.ranges.emplace_back(lba_start, lba_end);
            }
        }

        // SwapMagic 3.8 PAL is the same disc with its name in the executable and more rings from this zeroed file to the end of the track
        auto exe_it = find_file_extent(area_map, "/SLES_502.15");
        auto voice_it = find_file_extent(area_map, "/RES/ADS/VOICE.STR");
        if(!r.ranges.empty() && exe_it != area_map.end() && voice_it != area_map.end() && exe_it->lba < voice_it->lba && file_contains(data_reader, *exe_it, "SWAPMAGIC"))
        {
            r.name = "PS2/SwapMagic Ring";
            r.ranges.emplace_back(voice_it->lba, area_map.back().lba);
            r.open_end = true;
        }
    }
    // Codebreaker
    else if(volume_identifier == "CODEBREAKER" || volume_identifier == "ZONEFREE_DVD")
    {
        auto path_table_m_it = std::find_if(area_map.begin(), area_map.end(), [](const auto &area) { return area.type == iso9660::Area::Type::PATH_TABLE_M; });
        auto zero_it = find_file_extent(area_map, "/0.BIN");
        auto z_it = find_file_extent(area_map, "/Z.BIN");
        auto volume_end_it = std::find_if(area_map.begin(), area_map.end(), [](const auto &area) { return area.type == iso9660::Area::Type::VOLUME_END_MARKER; });

        if(path_table_m_it != area_map.end() && zero_it != area_map.end() && z_it != area_map.end() && volume_end_it != area_map.end())
        {
            r.name = "PS2/CodeBreaker Ring";
            r.ranges.emplace_back(path_table_m_it->lba + scale_up(path_table_m_it->size, FORM1_DATA_SIZE), zero_it->lba);
            r.ranges.emplace_back(z_it->lba + scale_up(z_it->size, FORM1_DATA_SIZE), volume_end_it->lba);
            r.open_end = true;
        }
    }
    // Datel EXE Ring
    else if(volume_identifier == "PSPGAMESHARK")
    {
        auto setup_exe_it = find_file_extent(area_map, "/SETUP.EXE");
        auto ico_it = find_file_extent(area_map, "/SHARKLOGOS.ICO");

        if(setup_exe_it != area_map.end() && ico_it != area_map.end())
        {
            std::vector<uint8_t> data(FORM1_DATA_SIZE);
            if(data_reader->read(data.data(), setup_exe_it->lba, 1) == 1)
            {
                uint64_t exe_size = get_pe_executable_extent(data);
                if(exe_size)
                {
                    r.name = "PC/Datel EXE Ring";
                    int32_t lba_start = setup_exe_it->lba + scale_up(exe_size, FORM1_DATA_SIZE);
                    r.ranges.emplace_back(lba_start, ico_it->lba);
                }
            }
        }
    }
    // Datel DVD Region X, the ring is inside a dummy file that starts in the unreadable sectors of the older Datel protection
    else if(volume_identifier == "DVDREGIONX")
    {
        auto big_it = find_file_extent(area_map, "/BIG.DAT");

        if(big_it != area_map.end())
        {
            r.name = "PS2/Datel BIG.DAT Ring";
            int32_t lba_end = big_it->lba + scale_up(big_it->size, FORM1_DATA_SIZE);
            r.ranges.emplace_back(big_it->lba, lba_end);
            r.open_start = true;
        }
    }
    // SwapMagic 2.0 has the same layout under the volume identifier AR2
    else if(volume_identifier == "ACTIONREPLAY" || volume_identifier == "AR2")
    {
        auto big_it = find_file_extent(area_map, "/BIG.DAT");
        auto boot_it = find_file_extent(area_map, "/SYSTEM.CNF");
        auto padding_it = find_file_extent(area_map, "/PADDING");
        auto movie_first_it = find_file_extent(area_map, "/keyboard.mpg");
        auto movie_last_it = find_file_extent(area_map, "/talknet.mpg");

        std::vector<uint8_t> data(FORM1_DATA_SIZE);
        // HD Advance (Datel Action Replay MAX based), the rings are in the dummy files before the boot files, in the padding file and in the movies, all zeroed,
        // the executable before the padding keeps the size of the original and its zeroed end is the signature
        if(!ring_swapmagic(r, data_reader, area_map) && big_it != area_map.end() && boot_it != area_map.end() && padding_it != area_map.end() && movie_first_it != area_map.end()
            && movie_last_it != area_map.end() && big_it->lba < boot_it->lba && boot_it->lba + 1 < padding_it->lba && padding_it->lba < movie_first_it->lba && movie_first_it->lba < movie_last_it->lba)
        {
            if(data_reader->read(data.data(), padding_it->lba - 1, 1) == 1 && std::all_of(data.begin(), data.end(), [](uint8_t b) { return !b; }))
            {
                r.name = "PS2/HD Advance Ring";
                r.ranges.emplace_back(big_it->lba, boot_it->lba);
                r.ranges.emplace_back(padding_it->lba, padding_it->lba + scale_up(padding_it->size, FORM1_DATA_SIZE));
                // one range for the movies, because a ring lies across the boundary of the last two and nothing can be located there
                r.ranges.emplace_back(movie_first_it->lba, movie_last_it->lba + scale_up(movie_last_it->size, FORM1_DATA_SIZE));
                r.open_start = true;
            }
        }
    }
    // CodeBreaker for Dreamcast (DC-X based), the rings are in the filler of the dummy file and in the data track of the first session, where nothing marks them
    else if(volume_identifier == "CDROM")
    {
        auto dummy_it = find_file_extent(area_map, "/DUMMY.BIM");
        auto boot_it = find_file_extent(area_map, "/PELICAN.BIN");

        if(dummy_it != area_map.end() && boot_it != area_map.end())
        {
            r.name = "DC/CodeBreaker Ring";
            r.ranges.emplace_back(dummy_it->lba, dummy_it->lba + scale_up(dummy_it->size, FORM1_DATA_SIZE));
            r.tracks_before = true;
        }
    }
    // Blaze (Wild Wild Racing based)
    else if(volume_identifier.empty())
    {
        auto movies_it = find_file_extent(area_map, "/MOVIES/CREDITS1.PSS");
        auto exe_it = find_file_extent(area_map, "/SLES_500.09");

        if(exe_it != area_map.end() && movies_it != area_map.end())
        {
            r.name = "PS2/WWR Ring";
            r.ranges.emplace_back(movies_it->lba, exe_it->lba);
        }
        // DC-X for Dreamcast, the rings are in the filler of its executable and in the data track of the first session, where nothing marks them,
        // the boot file follows the filler and is found only by the big-endian fields of its directory record
        else if(auto filler_it = find_file_extent(area_map, "/DC-X\xFF.EXE"); filler_it != area_map.end())
        {
            r.name = "DC/DC-X Ring";
            r.ranges.emplace_back(filler_it->lba, filler_it->lba + scale_up(filler_it->size, FORM1_DATA_SIZE));
            r.tracks_before = true;
        }
        // SwapMagic DVD (retail game based), the files of the original are listed but zeroed and a second volume for the same boot files sits at a fixed LBA,
        // the rings are in the gaps before and after the second volume and inside the zeroed dummy file, where nothing marks them
        else if(auto rom_it = find_file_extent(area_map, "/ROM_00.BIN"); rom_it != area_map.end() && iso9660::identifier_to_string(pvd.system_identifier) == "PLAYSTATION")
        {
            // the descriptor of the second volume sits at LBA 0x30000, the same number as the physical sector where the data area of a DVD starts
            constexpr int32_t SECOND_VOLUME_DESCRIPTOR_LBA = 0x30000;
            constexpr int32_t SECOND_VOLUME_LBA = SECOND_VOLUME_DESCRIPTOR_LBA - (int32_t)iso9660::SYSTEM_AREA_SIZE;

            auto file_it = std::find_if(area_map.begin(), area_map.end(), [](const auto &area) { return area.type == iso9660::Area::Type::FILE_EXTENT; });

            std::vector<uint8_t> data(FORM1_DATA_SIZE);
            iso9660::VolumeDescriptor descriptor;
            // the fixed LBA is read only when it lies before the first file of a zeroed original
            if(SECOND_VOLUME_DESCRIPTOR_LBA < file_it->lba && data_reader->read(data.data(), rom_it->lba, 1) == 1 && std::all_of(data.begin(), data.end(), [](uint8_t b) { return !b; })
                && data_reader->read((uint8_t *)&descriptor, SECOND_VOLUME_DESCRIPTOR_LBA, 1) == 1 && to_string_view(descriptor.standard_identifier) == iso9660::DESCRIPTOR_ID_CD)
            {
                // the ISO9660 map does not cover UDF structures, which come last in the metadata of both volumes
                auto main_end = udf::metadata_end(udf::area_map(data_reader, 0));
                auto second_end = udf::metadata_end(udf::area_map(data_reader, SECOND_VOLUME_LBA));
                if(main_end && second_end && *main_end < SECOND_VOLUME_LBA && *second_end > SECOND_VOLUME_LBA && *second_end < file_it->lba && file_it->lba <= rom_it->lba)
                {
                    r.name = "PS2/SwapMagic DVD Ring";
                    r.second_volume = SECOND_VOLUME_LBA;
                    r.ranges.emplace_back(*main_end, SECOND_VOLUME_LBA);
                    r.ranges.emplace_back(*second_end, file_it->lba);
                    r.ranges.emplace_back(rom_it->lba, rom_it->lba + scale_up(rom_it->size, FORM1_DATA_SIZE));
                }
            }
        }
    }
    // IMAPI dummy ring, the disc is mastered with the Windows IMAPI formatter, no program on the disc opens the file, the rings only break a copy of the whole disc and the files after them are read
    else if(auto dummy_it = std::find_if(area_map.begin(), area_map.end(), ring_dummy_file); dummy_it != area_map.end())
    {
        r.name = "PC/IMAPI Dummy Ring";
        r.ranges.emplace_back(dummy_it->lba, dummy_it->lba + scale_up(dummy_it->size, FORM1_DATA_SIZE));
    }

    if(!r.ranges.empty())
        ring = r;

    return ring;
}


// the LBA ranges of the filler tracks, a filler track keeps its first sector, which gives the track mode and the position of the range on any drive
export std::vector<std::pair<int32_t, int32_t>> ring_tracks_before(const TOC &toc, uint32_t session_number)
{
    std::vector<std::pair<int32_t, int32_t>> ranges;

    for(auto const &s : toc.sessions)
    {
        if(s.session_number >= session_number)
            continue;

        for(uint32_t i = 0; i + 1 < s.tracks.size(); ++i)
        {
            auto const &t = s.tracks[i];

            if(t.control & (uint8_t)ChannelQ::Control::DATA && t.track_number != bcd_decode(CD_LEADOUT_TRACK_NUMBER) && !t.indices.empty() && t.indices.front() + 1 < s.tracks[i + 1].lba_start)
                ranges.emplace_back(t.indices.front() + 1, s.tracks[i + 1].lba_start);
        }
    }

    return ranges;
}


std::string ring_ranges_string(const Ring &ring)
{
    std::string ranges_message;

    for(uint32_t i = 0; i < ring.ranges.size(); ++i)
        ranges_message += std::format("{}{}-{}", i ? ":" : "", ring.ranges[i].first, ring.ranges[i].second);

    return ranges_message;
}


// stores the LBA ranges of a ring as they are and describes them, a disc addressed by sector has no offset to locate
export std::string ring_protect_lba(Context &ctx, const Ring &ring)
{
    for(auto const &r : ring.ranges)
        ctx.protection.emplace_back(r.first, r.second);

    return std::format("{}, range: {}", ring.name, ring_ranges_string(ring));
}


// stores the located sample ranges of a ring and describes them, sample ranges go in the order of the ring LBA ranges
export std::string ring_protect(Context &ctx, const Ring &ring, std::span<const std::pair<int32_t, int32_t>> sample_ranges)
{
    std::string offset_message;

    for(uint32_t i = 0; i < ring.ranges.size(); ++i)
    {
        auto const &r = ring.ranges[i];
        auto const &s = sample_ranges[i];

        // an open range is not located at one of its ends and has no offset
        if((!ring.open_start || i) && (!ring.open_end || i + 1 < ring.ranges.size()))
        {
            int32_t offset_start = s.first - lba_to_sample(r.first, 0);
            int32_t offset_end = s.second - lba_to_sample(r.second, 0);
            if(offset_start != offset_end)
                offset_message = std::format(", offset: {:+}", offset_end);
        }

        ctx.protection.emplace_back(s.first, s.second);
    }

    if(ring.trim)
        ctx.protection_trim = true;

    return std::format("{}, range: {}{}", ring.name, ring_ranges_string(ring), offset_message);
}


// rings of one data track, found by its filesystem and located in the image
std::string detect_track_rings(Context &ctx, const TOC &toc, uint32_t session_number, int32_t track_start, int32_t track_end, std::fstream &fs_scram, std::fstream &fs_state)
{
    std::string protection;

    auto write_offset = track_offset_by_sync(track_start, track_end, fs_state, fs_scram);
    if(!write_offset)
        return protection;

    uint32_t file_offset = (track_start - LBA_START) * CD_DATA_SIZE + *write_offset * CD_SAMPLE_SIZE;
    auto form1_reader = std::make_unique<Image_SCRAM_Reader>(fs_scram, file_offset, track_end - track_start);

    // the area map throws on a logical block size that differs from the sector size
    iso9660::PrimaryVolumeDescriptor pvd;
    if(!iso9660::Browser::findDescriptor((iso9660::VolumeDescriptor &)pvd, form1_reader.get(), iso9660::VolumeDescriptorType::PRIMARY)
        || pvd.logical_block_size.lsb && pvd.logical_block_size.lsb != form1_reader->sectorSize())
        return protection;

    auto ring = detect_ring(form1_reader.get(), iso9660::area_map(form1_reader.get(), track_end - track_start));
    if(!ring)
        return protection;

    std::vector<std::pair<int32_t, int32_t>> sample_ranges;

    // shortcut: a filler track takes one offset for both of its ends, locate the end on its own when a disc shifts the offset inside a filler track
    uint32_t filler_count = 0;
    if(ring->tracks_before)
    {
        auto filler = ring_tracks_before(toc, session_number);
        for(auto const &f : filler)
        {
            auto offset = track_offset_by_sync(f.first - 1, f.second, fs_state, fs_scram);
            sample_ranges.emplace_back(lba_to_sample(f.first, offset ? *offset : *write_offset), lba_to_sample(f.second, offset ? *offset : *write_offset));
        }

        ring->ranges.insert(ring->ranges.begin(), filler.begin(), filler.end());
        filler_count = (uint32_t)filler.size();
    }

    for(uint32_t i = filler_count; i < ring->ranges.size(); ++i)
    {
        auto const &r = ring->ranges[i];

        // the first ring sector is skipped in a dump made with rings detection, the sectors before it give its position
        constexpr int32_t SECTORS_BEFORE = 4;
        int32_t sample_start = lba_to_sample(r.first, *write_offset);
        if(!ring->open_start || i)
        {
            auto offset_start = track_offset_by_sync(r.first - SECTORS_BEFORE, r.first, fs_state, fs_scram);
            sample_start = lba_to_sample(r.first, offset_start ? *offset_start : *write_offset);
        }

        int32_t sample_end = lba_to_sample(r.second + OVERREAD_COUNT, 0);
        if(!ring->open_end || i + 1 < ring->ranges.size())
        {
            auto offset_end = track_offset_by_sync(r.second, track_end, fs_state, fs_scram);
            sample_end = lba_to_sample(r.second, offset_end ? *offset_end : *write_offset);
        }

        sample_ranges.emplace_back(sample_start, sample_end);
    }

    protection = ring_protect(ctx, *ring, sample_ranges);

    return protection;
}


std::string detect_rings(Context &ctx, const TOC &toc, std::fstream &fs_scram, std::fstream &fs_state, uint32_t sectors_count, Options &options)
{
    std::string protection;

    for(uint32_t i = 0; i < toc.sessions.size() && protection.empty(); ++i)
    {
        auto const &s = toc.sessions[i];

        for(uint32_t j = 0; j + 1 < s.tracks.size() && protection.empty(); ++j)
        {
            auto const &t = s.tracks[j];

            if(!(t.control & (uint8_t)ChannelQ::Control::DATA) || t.track_number == bcd_decode(CD_LEADOUT_TRACK_NUMBER) || t.indices.empty())
                continue;

            int32_t track_end = std::min(s.tracks[j + 1].lba_start, (int32_t)sectors_count + LBA_START);
            protection = detect_track_rings(ctx, toc, s.session_number, t.indices.front(), track_end, fs_scram, fs_state);
        }
    }

    return protection;
}


std::string detect_datel(Context &ctx, const TOC &toc, std::fstream &fs_scram, std::fstream &fs_state, uint32_t sectors_count, Options &options)
{
    std::string protection;

    // single session with one track
    if(toc.sessions.size() != 1 || toc.sessions.front().tracks.size() != 2)
        return protection;

    // track is data track
    if(!(toc.sessions.front().tracks[0].control & (uint8_t)ChannelQ::Control::DATA))
        return protection;

    int32_t track1_start = toc.sessions.front().tracks[0].lba_start;
    int32_t track1_end = std::min(toc.sessions.front().tracks[1].lba_start, (int32_t)sectors_count + LBA_START);

    auto write_offset = track_offset_by_sync(track1_start, track1_end, fs_state, fs_scram);
    if(!write_offset)
        return protection;

    constexpr uint32_t first_file_lba = 23;

    std::string protected_filename;
    {
        uint32_t file_offset = (track1_start - LBA_START) * CD_DATA_SIZE + *write_offset * CD_SAMPLE_SIZE;
        auto form1_reader = std::make_unique<Image_SCRAM_Reader>(fs_scram, file_offset, track1_end - track1_start);

        iso9660::PrimaryVolumeDescriptor pvd;
        if(iso9660::Browser::findDescriptor((iso9660::VolumeDescriptor &)pvd, form1_reader.get(), iso9660::VolumeDescriptorType::PRIMARY))
        {
            auto root_directory = iso9660::Browser::rootDirectory(form1_reader.get(), pvd);

            static const std::string datel_files[] = { "DATA.DAT", "BIG.DAT", "DUMMY.ZIP" };
            for(auto const &f : datel_files)
            {
                // protection file exists
                auto entry = root_directory->subEntry(f);
                if(!entry)
                    continue;

                // first file on disc and starts from LBA 23
                if(entry->sectorsLBA() == first_file_lba)
                {
                    protected_filename = entry->name();
                    break;
                }
            }
        }
    }

    if(!protected_filename.empty())
    {
        std::pair<int32_t, int32_t> range(0, 0);
        uint32_t c2_sectors = 0;

        // the range runs from the first to the last C2 sector of the window, some discs or drives leave sectors without C2 errors in between
        for(int32_t lba = first_file_lba, lba_end = std::min(track1_end, 5000); lba < lba_end; ++lba)
        {
            std::vector<State> state(CD_DATA_SIZE_SAMPLES);
            read_entry(fs_state, (uint8_t *)state.data(), CD_DATA_SIZE_SAMPLES, lba - LBA_START, 1, -*write_offset, (uint8_t)State::ERROR_SKIP);

            if(std::any_of(state.begin(), state.end(), [](State s) { return s == State::ERROR_C2; }))
            {
                if(!range.first)
                    range.first = lba;
                range.second = lba + 1;
                ++c2_sectors;
            }
        }

        if(range.second > range.first)
        {
            protection = std::format("PS2/Datel {}, C2: {}, range: {}-{}", protected_filename, c2_sectors, range.first, range.second - 1);

            ctx.protection.emplace_back(lba_to_sample(range.first, *write_offset), lba_to_sample(range.second, *write_offset));
        }
    }

    return protection;
}


std::string detect_safedisc(Context &ctx, const TOC &toc, std::fstream &fs_scram, std::fstream &fs_state, uint32_t sectors_count, Options &options)
{
    std::string protection;

    // single session with at least one track
    if(toc.sessions.size() != 1 || toc.sessions.front().tracks.size() < 2)
        return protection;

    // first track is data
    if(!(toc.sessions.front().tracks[0].control & (uint8_t)ChannelQ::Control::DATA))
        return protection;

    int32_t track1_start = toc.sessions.front().tracks[0].lba_start;
    int32_t track1_end = std::min(toc.sessions.front().tracks[1].lba_start, (int32_t)sectors_count + LBA_START);

    auto write_offset = track_offset_by_sync(track1_start, track1_end, fs_state, fs_scram);
    if(!write_offset)
        return protection;

    uint32_t file_offset = (track1_start - LBA_START) * CD_DATA_SIZE + *write_offset * CD_SAMPLE_SIZE;
    auto form1_reader = std::make_unique<Image_SCRAM_Reader>(fs_scram, file_offset, track1_end - track1_start);

    iso9660::PrimaryVolumeDescriptor pvd;
    if(iso9660::Browser::findDescriptor((iso9660::VolumeDescriptor &)pvd, form1_reader.get(), iso9660::VolumeDescriptorType::PRIMARY))
    {
        auto root_directory = iso9660::Browser::rootDirectory(form1_reader.get(), pvd);

        auto entry = root_directory->subEntry("00000001.TMP");

        bool safedisc_lite = false;
        if(!entry)
        {
            entry = root_directory->subEntry("00000001.LT1");
            safedisc_lite = true;
        }

        if(entry)
        {
            int32_t lba_start = entry->sectorsLBA() + entry->sectorsSize();

            // limit error search to the max gap size if next file is not found
            int32_t lba_end = lba_start + (safedisc_lite ? 1500 : 10000);

            auto entries = root_directory->entries();
            for(auto &e : entries)
            {
                if(e->isDirectory())
                    continue;

                auto entry_offset = e->sectorsLBA();
                if(entry_offset <= lba_start)
                    continue;

                if(entry_offset < lba_end)
                    lba_end = entry_offset;
            }

            std::vector<int32_t> errors;

            for(int32_t lba = lba_start; lba < lba_end; ++lba)
            {
                std::vector<State> state(CD_DATA_SIZE_SAMPLES);
                read_entry(fs_state, (uint8_t *)state.data(), CD_DATA_SIZE_SAMPLES, lba - LBA_START, 1, -*write_offset, (uint8_t)State::ERROR_SKIP);

                if(std::any_of(state.begin(), state.end(), [](State s) { return s == State::ERROR_C2; }))
                    errors.push_back(lba);
            }

            if(!errors.empty())
            {
                protection = std::format("SafeDisc {}{}, C2: {}, gap range: {}-{}", safedisc_lite ? "Lite " : "", entry->name(), errors.size(), lba_start, lba_end - 1);

                for(auto e : errors)
                    ctx.protection.emplace_back(lba_to_sample(e, *write_offset), lba_to_sample(e + 1, *write_offset));
            }
        }
    }

    return protection;
}


std::string detect_datel_faketoc(Context &ctx, const TOC &toc, std::fstream &fs_scram, std::fstream &fs_state, uint32_t sectors_count, Options &options)
{
    std::string protection;

    // single session with one track
    if(toc.sessions.size() != 1 || toc.sessions.front().tracks.size() != 2)
        return protection;

    // track is data
    if(!(toc.sessions.front().tracks[0].control & (uint8_t)ChannelQ::Control::DATA))
        return protection;

    int32_t track1_start = toc.sessions.front().tracks[0].lba_start;
    int32_t track1_end = std::min(toc.sessions.front().tracks[1].lba_start, (int32_t)sectors_count + LBA_START);

    auto write_offset = track_offset_by_sync(track1_start, track1_end, fs_state, fs_scram);
    if(!write_offset)
        return protection;

    uint32_t file_offset = (track1_start - LBA_START) * CD_DATA_SIZE + *write_offset * CD_SAMPLE_SIZE;
    auto form1_reader = std::make_unique<Image_SCRAM_Reader>(fs_scram, file_offset, track1_end - track1_start);

    int32_t leadout_lba = toc.sessions.front().tracks.back().lba_start;

    iso9660::PrimaryVolumeDescriptor pvd;
    if(iso9660::Browser::findDescriptor((iso9660::VolumeDescriptor &)pvd, form1_reader.get(), iso9660::VolumeDescriptorType::PRIMARY))
    {
        // most (or all) Datel PS2 discs are FakeTOC, usually it's not a problem and we just get a track that is padded with zeroed lead-out sectors in the end
        if(pvd.volume_space_size.lsb != leadout_lba)
        {
            protection = std::format("PS2/Datel FakeTOC, lead-out: {}, ISO9660 size: {}", leadout_lba, pvd.volume_space_size.lsb);

            // however sometimes, late sectors are unreadable due to being on the disc edge
            // common lead-out values that may require trimming: 305571, 323849, 368849, 449849

            // trim track to ISO9660 size for the lead-out values that guarantee the errors
            const std::set<int32_t> FAKE_LEADOUT_LBA{ 368849, 449849 };
            if(FAKE_LEADOUT_LBA.find(leadout_lba) != FAKE_LEADOUT_LBA.end())
                ctx.protection_trim = true;

            // other values may require a manually specified option if there are errors in the end
        }
    }

    return protection;
}


std::string detect_breakerpro_faketoc(Context &ctx, const TOC &toc, std::fstream &fs_scram, std::fstream &fs_state, uint32_t sectors_count, Options &options)
{
    std::string protection;

    // single session with one track
    if(toc.sessions.size() != 1 || toc.sessions.front().tracks.size() != 2)
        return protection;

    // track is data
    if(!(toc.sessions.front().tracks[0].control & (uint8_t)ChannelQ::Control::DATA))
        return protection;

    int32_t track1_start = toc.sessions.front().tracks[0].lba_start;
    int32_t track1_end = std::min(toc.sessions.front().tracks[1].lba_start, (int32_t)sectors_count + LBA_START);

    auto write_offset = track_offset_by_sync(track1_start, track1_end, fs_state, fs_scram);
    if(!write_offset)
        return protection;

    uint32_t file_offset = (track1_start - LBA_START) * CD_DATA_SIZE + *write_offset * CD_SAMPLE_SIZE;
    auto form1_reader = std::make_unique<Image_SCRAM_Reader>(fs_scram, file_offset, track1_end - track1_start);

    int32_t leadout_lba = toc.sessions.front().tracks.back().lba_start;

    iso9660::PrimaryVolumeDescriptor pvd;
    if(iso9660::Browser::findDescriptor((iso9660::VolumeDescriptor &)pvd, form1_reader.get(), iso9660::VolumeDescriptorType::PRIMARY))
    {
        auto volume_identifier = iso9660::identifier_to_string(pvd.volume_identifier);
        if(volume_identifier == "BREAKER PRO" && leadout_lba == 449849)
        {
            protection = std::format("PSX/BreakerPro FakeTOC, lead-out: {}, ISO9660 size: {}", leadout_lba, pvd.volume_space_size.lsb);

            ctx.protection_trim = true;
        }
    }

    return protection;
}


export int redumper_protection(Context &ctx, Options &options)
{
    int exit_code = 0;

    auto image_prefix = (std::filesystem::path(options.image_path) / options.image_name).generic_string();

    if(std::filesystem::exists(image_prefix + ".sdram") || std::filesystem::exists(image_prefix + ".sbram"))
        return exit_code;

    // a disc addressed by sector has only rings, found by the filesystem alone
    if(std::filesystem::exists(image_prefix + ".iso"))
    {
        Image_ISO_Reader data_reader(image_prefix + ".iso");

        // the area map throws on a logical block size that differs from the sector size
        iso9660::PrimaryVolumeDescriptor pvd;
        if(iso9660::Browser::findDescriptor((iso9660::VolumeDescriptor &)pvd, &data_reader, iso9660::VolumeDescriptorType::PRIMARY)
            && (!pvd.logical_block_size.lsb || pvd.logical_block_size.lsb == data_reader.sectorSize()))
        {
            if(auto ring = detect_ring(&data_reader, iso9660::area_map(&data_reader, data_reader.sectorsCount())); ring)
                LOG("protection: {}", ring_protect_lba(ctx, *ring));
        }

        return exit_code;
    }

    std::vector<uint8_t> toc_buffer = read_vector(image_prefix + ".toc");
    std::vector<uint8_t> full_toc_buffer;
    if(std::filesystem::exists(image_prefix + ".fulltoc"))
        full_toc_buffer = read_vector(image_prefix + ".fulltoc");

    auto toc = toc_choose(toc_buffer, full_toc_buffer);

    std::fstream fs_scram(image_prefix + ".scram", std::fstream::in | std::fstream::binary);
    if(!fs_scram.is_open())
        throw_line("unable to open file ({})", image_prefix + ".scram");

    std::fstream fs_state(image_prefix + ".state", std::fstream::in | std::fstream::binary);
    if(!fs_state.is_open())
        throw_line("unable to open file ({})", image_prefix + ".state");

    auto sectors_count = (uint32_t)(std::filesystem::file_size(image_prefix + ".state") / CD_DATA_SIZE_SAMPLES);

    std::vector<std::string> protections;

    auto rings = detect_rings(ctx, toc, fs_scram, fs_state, sectors_count, options);
    if(!rings.empty())
        protections.push_back(rings);

    auto datel = detect_datel(ctx, toc, fs_scram, fs_state, sectors_count, options);
    // check other protections
    if(datel.empty())
    {
        auto breakerpro_faketoc = detect_breakerpro_faketoc(ctx, toc, fs_scram, fs_state, sectors_count, options);
        if(!breakerpro_faketoc.empty())
            protections.push_back(breakerpro_faketoc);

        auto safedisc = detect_safedisc(ctx, toc, fs_scram, fs_state, sectors_count, options);
        if(!safedisc.empty())
            protections.push_back(safedisc);
    }
    // Datel detected
    else
    {
        protections.push_back(datel);

        auto datel_faketoc = detect_datel_faketoc(ctx, toc, fs_scram, fs_state, sectors_count, options);
        if(!datel_faketoc.empty())
            protections.push_back(datel_faketoc);
    }

    if(protections.size() <= 1)
        LOG("protection: {}", protections.empty() ? "none" : protections.front());
    else
    {
        LOG("protections: ");
        for(auto const &p : protections)
            LOG("  {}", p);
    }

    return exit_code;
}

}
