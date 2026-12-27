module;
#include <algorithm>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <vector>
#include "throw_line.hh"

export module rings;

import cd.cd;
import cd.cdrom;
import cd.common;
import cd.dreamcast;
import cd.protection;
import cd.scrambler;
import cd.subcode;
import cd.toc;
import common;
import drive;
import dvd.dump;
import filesystem.iso9660;
import filesystem.udf;
import options;
import readers.data_reader;
import readers.disc_read_reader;
import scsi.cmd;
import scsi.sptd;
import utils.logger;
import utils.misc;



namespace gpsxre
{

int32_t read_scrambled(SPTD &sptd, const DriveConfig &drive_config, uint8_t *sector, uint32_t lba)
{
    std::vector<uint8_t> sector_buffer(CD_RAW_DATA_SIZE);
    std::span<const uint8_t> sector_data(sector_buffer.begin(), CD_DATA_SIZE);
    std::span<const uint8_t> sector_c2(sector_buffer.begin() + CD_DATA_SIZE, CD_C2_SIZE);

    constexpr uint32_t sectors_count = 2;
    std::vector<uint8_t> sectors(CD_DATA_SIZE * sectors_count);
    for(uint32_t i = 0; i < sectors_count; ++i)
    {
        int32_t lba_current = lba + i;
        bool unscrambled = false;
        SPTD::Status status = read_sector(sptd, sector_buffer.data(), unscrambled, drive_config, lba_current, false);
        if(status.status_code)
            throw_line("SCSI error (LBA: {}, status: {})", lba_current, SPTD::StatusMessage(status));
        if(unscrambled)
            throw_line("unscrambled read (LBA: {})", lba_current);
        auto c2_bits = c2_bits_count(sector_c2);
        if(c2_bits)
            throw_line("C2 error (LBA: {}, bits: {})", lba_current, c2_bits);

        std::span<uint8_t> sectors_out(sectors.begin() + i * CD_DATA_SIZE, CD_DATA_SIZE);
        std::copy(sector_data.begin(), sector_data.end(), sectors_out.begin());
    }

    auto it = std::search(sectors.begin(), sectors.end(), std::begin(CD_DATA_SYNC), std::end(CD_DATA_SYNC));
    if(it == sectors.end())
        throw_line("sync not found (LBA: {})", lba);

    // there might be an incomplete sector followed by a complete sector (another sync)
    auto it2 = std::search(it + sizeof(CD_DATA_SYNC), sectors.end(), std::begin(CD_DATA_SYNC), std::end(CD_DATA_SYNC));
    if(it2 != sectors.end() && std::distance(it, it2) < CD_DATA_SIZE)
        it = it2;

    auto sync_index = (uint32_t)std::distance(sectors.begin(), it);
    if(sync_index + CD_DATA_SIZE > sectors.size())
        throw_line("not enough data (LBA: {})", lba);

    std::span<uint8_t> s(&sectors[sync_index], CD_DATA_SIZE);
    Scrambler::process(sector, &s[0], 0, s.size());

    return lba_to_sample(lba, -drive_config.read_offset + sync_index / CD_SAMPLE_SIZE);
}


int32_t find_sample_offset(SPTD &sptd, const DriveConfig &drive_config, int32_t lba)
{
    int32_t sample_offset = 0;

    int32_t index_shift = 0;
    std::set<int32_t> history;
    history.insert(index_shift);
    for(;;)
    {
        Sector sector;
        sample_offset = read_scrambled(sptd, drive_config, (uint8_t *)&sector, lba + index_shift);
        int32_t sector_lba = BCDMSF_to_LBA(sector.header.address);

        int32_t shift = lba - sector_lba;
        if(shift)
        {
            index_shift += shift;
            if(!history.insert(index_shift).second)
                throw_line("infinite loop detected (LBA: {}, shift: {:+})", sector_lba, index_shift);
        }
        else
            break;
    }

    return sample_offset;
}


void log_area_map(const std::vector<iso9660::Area> &area_map)
{
    LOG("ISO9660 map: ");
    for(auto const &area : area_map)
    {
        auto count = scale_up(area.size, FORM1_DATA_SIZE);
        LOG("LBA: [{:6} .. {:6}), count: {:6}, size: {:9}, type: {}{}", area.lba, area.lba + count, count, area.size, iso9660::area_type_to_string(area.type),
            area.name.empty() ? "" : std::format(", name: {}", area.name));
    }
    LOG("");
}


void log_udf_map(DataReader *data_reader, int32_t base)
{
    auto udf_map = udf::area_map(data_reader, base);
    if(udf_map.empty())
        return;

    LOG("UDF map: ");
    for(auto const &area : udf_map)
    {
        auto count = scale_up(area.size, FORM1_DATA_SIZE);
        LOG("LBA: [{:6} .. {:6}), count: {:6}, size: {:9}, type: {}{}", area.lba, area.lba + count, count, area.size, udf::area_type_to_string(area.type),
            area.name.empty() ? "" : std::format(", name: {}", area.name));
    }
    LOG("");
}


// a disc addressed by sector has no offset to locate, the LBA ranges of a ring are stored as they are
void rings_dvd(Context &ctx)
{
    auto data_reader = std::make_unique<Disc_READ_Reader>(*ctx.sptd, 0);

    // the area map throws on a logical block size that differs from the sector size
    iso9660::PrimaryVolumeDescriptor pvd;
    if(!iso9660::Browser::findDescriptor((iso9660::VolumeDescriptor &)pvd, data_reader.get(), iso9660::VolumeDescriptorType::PRIMARY)
        || pvd.logical_block_size.lsb && pvd.logical_block_size.lsb != data_reader->sectorSize())
        return;

    auto area_map = iso9660::area_map(data_reader.get(), get_sectors_count_capacity(*ctx.sptd));
    if(area_map.empty())
        return;

    log_area_map(area_map);
    log_udf_map(data_reader.get(), 0);

    auto ring = detect_ring(data_reader.get(), area_map);
    if(!ring)
        return;

    // the ranges of a ring that go by a second volume are not in the maps above
    if(ring->second_volume)
    {
        int32_t base = *ring->second_volume;
        auto second_reader = std::make_unique<Disc_READ_Reader>(*ctx.sptd, base);

        iso9660::PrimaryVolumeDescriptor second_pvd;
        if(iso9660::Browser::findDescriptor((iso9660::VolumeDescriptor &)second_pvd, second_reader.get(), iso9660::VolumeDescriptorType::PRIMARY)
            && (!second_pvd.logical_block_size.lsb || second_pvd.logical_block_size.lsb == second_reader->sectorSize()))
        {
            LOG("second volume (LBA: {})", base);

            // a moved volume keeps either its size or its absolute end, the area map takes a size above the sectors count as the end
            uint32_t space_size = second_pvd.volume_space_size.lsb;
            log_area_map(iso9660::area_map(second_reader.get(), space_size > (uint32_t)base ? space_size - base : space_size));
            log_udf_map(second_reader.get(), base);
        }
    }

    LOG("protection: {}", ring_protect_lba(ctx, *ring));
}


export int redumper_rings(Context &ctx, Options &options)
{
    int exit_code = 0;

    if(ctx.disc_type == DiscType::DVD)
        rings_dvd(ctx);

    if(ctx.disc_type != DiscType::CD)
        return exit_code;

    auto toc = toc_choose(toc_read(*ctx.sptd), toc_full_read(*ctx.sptd));

    for(auto &s : toc.sessions)
    {
        for(uint32_t i = 0; i + 1 < s.tracks.size(); ++i)
        {
            auto &t = s.tracks[i];

            if(!(t.control & (uint8_t)ChannelQ::Control::DATA) || t.track_number == bcd_decode(CD_LEADOUT_TRACK_NUMBER) || t.indices.empty())
                continue;

            // auto data_reader = std::make_unique<Disc_READ_CDDA_Reader>(*ctx.sptd, ctx.drive_config, t.indices.front());
            auto data_reader = std::make_unique<Disc_READ_Reader>(*ctx.sptd, t.indices.front());

            auto area_map = iso9660::area_map(data_reader.get(), s.tracks[i + 1].lba_start - t.indices.front());
            if(area_map.empty())
                continue;

            log_area_map(area_map);

            if(auto system_area = iso9660::Browser::readSystemArea(data_reader.get()); toc.sessions.size() == 1 && dreamcast::detect(system_area))
            {
                ctx.dreamcast = true;
                LOG("dreamcast: GD-ROM detected");
            }

            if(auto ring = detect_ring(data_reader.get(), area_map); ring)
            {
                std::vector<std::pair<int32_t, int32_t>> sample_ranges;

                // shortcut: a filler track takes one offset for both of its ends, locate the end on its own when a disc shifts the offset inside a filler track
                uint32_t filler_count = 0;
                if(ring->tracks_before)
                {
                    auto filler = ring_tracks_before(toc, s.session_number);
                    for(auto const &f : filler)
                    {
                        int32_t sample_start = find_sample_offset(*ctx.sptd, ctx.drive_config, f.first);
                        sample_ranges.emplace_back(sample_start, sample_start + lba_to_sample(f.second, 0) - lba_to_sample(f.first, 0));
                    }

                    ring->ranges.insert(ring->ranges.begin(), filler.begin(), filler.end());
                    filler_count = (uint32_t)filler.size();
                }

                for(uint32_t j = filler_count; j < ring->ranges.size(); ++j)
                {
                    auto const &r = ring->ranges[j];

                    int32_t sample_start = lba_to_sample(r.first, 0);
                    if(!ring->open_start || j)
                        sample_start = find_sample_offset(*ctx.sptd, ctx.drive_config, r.first);

                    // make sure not to read past the end of the disc
                    int32_t sample_end = lba_to_sample(r.second + OVERREAD_COUNT, 0);
                    if(!ring->open_end || j + 1 < ring->ranges.size())
                        sample_end = find_sample_offset(*ctx.sptd, ctx.drive_config, r.second);

                    sample_ranges.emplace_back(sample_start, sample_end);
                }

                LOG("protection: {}", ring_protect(ctx, *ring, sample_ranges));
            }
        }
    }

    return exit_code;
}

}
