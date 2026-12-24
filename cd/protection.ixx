module;
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>
#include "throw_line.hh"

export module cd.protection;

import cd.cd;
import cd.cdrom;
import cd.common;
import cd.scrambler;
import cd.subcode;
import cd.toc;
import common;
import filesystem.iso9660;
import options;
import readers.data_reader;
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
};


std::vector<iso9660::Area>::const_iterator find_file_extent(const std::vector<iso9660::Area> &area_map, const std::string &name)
{
    return std::find_if(area_map.begin(), area_map.end(), [&name](const auto &area) { return area.type == iso9660::Area::Type::FILE_EXTENT && area.name == name; });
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

    // Datel V2 (Crazy Taxi based)
    if(volume_identifier == "CRAZY_TAXI")
    {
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
    }

    if(!r.ranges.empty())
        ring = r;

    return ring;
}


// stores the located sample ranges of a ring and describes them, sample ranges go in the order of the ring LBA ranges
export std::string ring_protect(Context &ctx, const Ring &ring, std::span<const std::pair<int32_t, int32_t>> sample_ranges)
{
    std::string ranges_message;
    std::string offset_message;

    for(uint32_t i = 0; i < ring.ranges.size(); ++i)
    {
        auto const &r = ring.ranges[i];
        auto const &s = sample_ranges[i];

        ranges_message += std::format("{}{}-{}", i ? ":" : "", r.first, r.second);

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

    return std::format("{}, range: {}{}", ring.name, ranges_message, offset_message);
}


std::string detect_rings(Context &ctx, const TOC &toc, std::fstream &fs_scram, std::fstream &fs_state, uint32_t sectors_count, Options &options)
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

    // the area map throws on a logical block size that differs from the sector size
    iso9660::PrimaryVolumeDescriptor pvd;
    if(!iso9660::Browser::findDescriptor((iso9660::VolumeDescriptor &)pvd, form1_reader.get(), iso9660::VolumeDescriptorType::PRIMARY)
        || pvd.logical_block_size.lsb && pvd.logical_block_size.lsb != form1_reader->sectorSize())
        return protection;

    auto ring = detect_ring(form1_reader.get(), iso9660::area_map(form1_reader.get(), track1_end - track1_start));
    if(!ring)
        return protection;

    std::vector<std::pair<int32_t, int32_t>> sample_ranges;
    for(uint32_t i = 0; i < ring->ranges.size(); ++i)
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
            auto offset_end = track_offset_by_sync(r.second, track1_end, fs_state, fs_scram);
            sample_end = lba_to_sample(r.second, offset_end ? *offset_end : *write_offset);
        }

        sample_ranges.emplace_back(sample_start, sample_end);
    }

    protection = ring_protect(ctx, *ring, sample_ranges);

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


std::string detect_discguard(Context &ctx, const TOC &toc, const std::vector<ChannelQ> &subq, std::fstream &fs_scram, std::fstream &fs_state, uint32_t sectors_count, Options &options)
{
    const int32_t DISCGUARD_LBA_START = 300; // semi-weak sectors begin at 299
    const int32_t DISCGUARD_LBA_END = 371;   // semi-weak sectors end at 1197 (inclusive)

    std::string protection;

    // single session with at least one track
    if(toc.sessions.size() != 1 || toc.sessions.front().tracks.size() < 2)
        return protection;

    // track 1 is mode 2 data
    if(!(toc.sessions.front().tracks[0].control & (uint8_t)ChannelQ::Control::DATA))
        return protection;

    int32_t track1_start = toc.sessions.front().tracks[0].lba_start;
    int32_t track1_end = std::min(toc.sessions.front().tracks[1].lba_start, (int32_t)sectors_count + LBA_START);

    // subchannel covers the track and the Q MSF range below
    if((int32_t)subq.size() + LBA_START < std::max(track1_end, 751))
        return protection;

    // subQ has index 02 from LBA 450-525
    uint32_t index2_matches = 0;
    for(int32_t lba = 450; lba <= 525; ++lba)
    {
        auto &Q = subq[lba - LBA_START];
        if(Q.adr == 1 && bcd_decode(Q.mode1.tno) == toc.sessions.front().tracks[0].track_number && bcd_decode(Q.mode1.point_index) == 2)
            ++index2_matches;
    }
    if(index2_matches * 2 < 525 - 450 + 1)
        return protection;

    // Q MSF seconds are set to 29 in LBA 675-750
    uint32_t msf_matches = 0;
    for(int32_t lba = 675; lba <= 750; ++lba)
    {
        auto &Q = subq[lba - LBA_START];
        if(Q.adr == 1 && Q.mode1.msf.s == 0x29)
            ++msf_matches;
    }
    if(msf_matches * 2 < 750 - 675 + 1)
        return protection;

    auto write_offset = track_offset_by_sync(track1_start, track1_end, fs_state, fs_scram);
    if(!write_offset)
        return protection;

    // LBA 299 must be form 2 with zeroed user data before descrambling
    const int32_t DISCGUARD_LBA_CHECK = 299;
    std::vector<uint8_t> sector(CD_DATA_SIZE);
    read_entry(fs_scram, sector.data(), CD_DATA_SIZE, DISCGUARD_LBA_CHECK - LBA_START, 1, -*write_offset * CD_SAMPLE_SIZE, 0);

    Sector &s = *(Sector *)sector.data();
    if(!is_zeroed(s.mode2.xa.form2.user_data, sizeof(s.mode2.xa.form2.user_data)))
        return protection;

    int32_t lba_check = DISCGUARD_LBA_CHECK;
    Scrambler scrambler;
    if(!scrambler.descramble(sector.data(), &lba_check))
        return protection;

    const uint8_t DISCGUARD_FORM2_SUBHEADER[] = { 0x00, 0x00, (uint8_t)CDXAMode::FORM2, 0x00 };
    if(s.header.mode != 2 || memcmp(&s.mode2.xa.sub_header, DISCGUARD_FORM2_SUBHEADER, sizeof(DISCGUARD_FORM2_SUBHEADER)) != 0
        || memcmp(&s.mode2.xa.sub_header_copy, DISCGUARD_FORM2_SUBHEADER, sizeof(DISCGUARD_FORM2_SUBHEADER)) != 0)
        return protection;

    uint32_t c2_sectors = 0;

    for(int32_t lba = DISCGUARD_LBA_START; lba < DISCGUARD_LBA_END; ++lba)
    {
        std::vector<State> state(CD_DATA_SIZE_SAMPLES);
        read_entry(fs_state, (uint8_t *)state.data(), CD_DATA_SIZE_SAMPLES, lba - LBA_START, 1, -*write_offset, (uint8_t)State::ERROR_SKIP);

        if(std::any_of(state.begin(), state.end(), [](State s) { return s == State::ERROR_C2; }))
            ++c2_sectors;
    }

    protection = std::format("DiscGuard, C2: {}", c2_sectors);

    // weak sectors are mastered with the same content on every disc, whole range is protected
    ctx.protection.emplace_back(lba_to_sample(DISCGUARD_LBA_START, *write_offset), lba_to_sample(DISCGUARD_LBA_END, *write_offset));
    ctx.discguard = std::pair(DISCGUARD_LBA_START, DISCGUARD_LBA_END);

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

    if(std::filesystem::exists(image_prefix + ".iso") || std::filesystem::exists(image_prefix + ".sdram") || std::filesystem::exists(image_prefix + ".sbram"))
        return exit_code;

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

    std::vector<ChannelQ> subq;
    if(std::filesystem::exists(image_prefix + ".subcode"))
    {
        std::vector<ChannelP> subp;
        subcode_load_subpq(subp, subq, image_prefix + ".subcode");
        if(!subcode_correct_subq(subq.data(), subq.size()))
            subq.clear();
    }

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

        auto discguard = detect_discguard(ctx, toc, subq, fs_scram, fs_state, sectors_count, options);
        if(!discguard.empty())
            protections.push_back(discguard);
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
