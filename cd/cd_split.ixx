module;
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include "throw_line.hh"

export module cd.split;

import cd.cd;
import cd.cdrom;
import cd.common;
import cd.dreamcast;
import cd.ecc;
import cd.edc;
import cd.offset_manager;
import cd.pid;
import cd.scrambler;
import cd.subcode;
import cd.toc;
import common;
import filesystem.iso9660;
import hash.sha1;
import options;
import range;
import readers.image_scram_reader;
import rom_entry;
import scsi.mmc;
import utils.file_io;
import utils.logger;
import utils.misc;
import utils.strings;



namespace gpsxre
{

const uint32_t OFFSET_DEVIATION_MAX = CD_PREGAP_SIZE * CD_DATA_SIZE_SAMPLES;
const uint32_t OFFSET_SHIFT_MAX_SECTORS = 4;
const uint32_t OFFSET_SHIFT_SYNC_TOLERANCE = 2;


// run of consecutive data sectors
struct SyncRecord
{
    int32_t lba;
    uint32_t count;
    int32_t sample_offset;
};


int32_t byte_offset_by_magic(int32_t lba_start, int32_t lba_end, std::fstream &state_fs, std::fstream &scm_fs, const std::vector<uint8_t> &magic)
{
    int32_t write_offset = std::numeric_limits<int32_t>::max();

    if(lba_start > lba_end)
    {
        return write_offset;
    }
    const uint32_t sectors_to_check = lba_end - lba_start;

    std::vector<uint8_t> data(sectors_to_check * CD_DATA_SIZE);
    std::vector<State> state(sectors_to_check * CD_DATA_SIZE_SAMPLES);

    read_entry(scm_fs, data.data(), CD_DATA_SIZE, lba_start - LBA_START, sectors_to_check, 0, 0);
    read_entry(state_fs, (uint8_t *)state.data(), CD_DATA_SIZE_SAMPLES, lba_start - LBA_START, sectors_to_check, 0, (uint8_t)State::ERROR_SKIP);

    bool data_correct = true;
    for(auto const &s : state)
        if(s == State::ERROR_SKIP || s == State::ERROR_C2)
        {
            data_correct = false;
            continue;
        }

    if(data_correct)
    {
        auto it = std::search(data.begin(), data.end(), magic.begin(), magic.end());
        if(it != data.end())
            write_offset = (uint32_t)(it - data.begin());
    }

    return write_offset;
}


int32_t iso9660_trim_if_needed(Context &ctx, const TOC::Session::Track &t, std::fstream &scm_fs, std::shared_ptr<const OffsetManager> offset_manager, const Options &options)
{
    int32_t lba_end = t.lba_end;

    if((ctx.protection_trim && *ctx.protection_trim || options.filesystem_trim) && t.control & (uint8_t)ChannelQ::Control::DATA && !t.indices.empty())
    {
        uint32_t file_offset = (t.indices.front() - LBA_START) * CD_DATA_SIZE + offset_manager->getOffset(t.indices.front()) * CD_SAMPLE_SIZE;
        auto form1_reader = std::make_unique<Image_SCRAM_Reader>(scm_fs, file_offset, t.lba_end - t.indices.front());

        iso9660::PrimaryVolumeDescriptor pvd;
        if(iso9660::Browser::findDescriptor((iso9660::VolumeDescriptor &)pvd, form1_reader.get(), iso9660::VolumeDescriptorType::PRIMARY))
            lba_end = t.indices.front() + pvd.volume_space_size.lsb;
    }

    return lba_end;
}


bool optional_track(uint32_t track_number)
{
    return track_number == 0x00 || track_number == bcd_decode(CD_LEADOUT_TRACK_NUMBER);
}


void fill_track_modes(Context &ctx, TOC &toc, std::fstream &scm_fs, std::fstream &state_fs, std::shared_ptr<const OffsetManager> offset_manager, const Options &options)
{
    Scrambler scrambler;
    std::vector<uint8_t> sector(CD_DATA_SIZE);
    std::vector<State> state(CD_DATA_SIZE_SAMPLES);

    // discs with offset shift usually have some corruption in a couple of transitional sectors preventing normal descramble detection,
    // as everything is scrambled in this case, force descrambling
    bool force_descramble = offset_manager->isVariable();

    for(auto &s : toc.sessions)
    {
        for(auto &t : s.tracks)
        {
            // skip empty tracks
            if(t.lba_end == t.lba_start)
                continue;

            // skip audio tracks
            if(!(t.control & (uint8_t)ChannelQ::Control::DATA))
                continue;

            const uint8_t data_mode_invalid = 3;

            auto lba_end = iso9660_trim_if_needed(ctx, t, scm_fs, offset_manager, options);

            for(int32_t lba = t.lba_start; lba < lba_end; ++lba)
            {
                // skip erroneous sectors
                read_entry(state_fs, (uint8_t *)state.data(), CD_DATA_SIZE_SAMPLES, lba - LBA_START, 1, -offset_manager->getOffset(lba), (uint8_t)State::ERROR_SKIP);
                if(std::any_of(state.begin(), state.end(), [](State s) { return s == State::ERROR_SKIP || s == State::ERROR_C2; }))
                    continue;

                read_entry(scm_fs, sector.data(), CD_DATA_SIZE, lba - LBA_START, 1, -offset_manager->getOffset(lba) * CD_SAMPLE_SIZE, 0);

                bool success = true;
                if(force_descramble)
                    scrambler.process(sector.data(), sector.data(), 0, sector.size());
                else
                    success = scrambler.descramble(sector.data(), &lba);

                if(success)
                {
                    auto mode = ((Sector *)sector.data())->header.mode;
                    if(mode < data_mode_invalid)
                    {
                        t.data_mode = mode;

                        // some systems have mixed mode gaps (SS), prioritize index1 mode
                        if(t.indices.empty() || lba >= t.indices.front())
                            break;
                    }
                }
            }
        }
    }
}


bool sector_is_protected(int32_t lba, std::shared_ptr<const OffsetManager> offset_manager, const std::vector<Range<int32_t>> &protection)
{
    int32_t sample = lba_to_sample(lba, offset_manager->getOffset(lba));
    for(uint32_t i = 0; i < CD_DATA_SIZE_SAMPLES; ++i)
        if(find_range(protection, sample + (int32_t)i) != nullptr)
            return true;

    return false;
}


bool check_tracks(Context &ctx, TOC &toc, std::fstream &scm_fs, std::fstream &state_fs, std::shared_ptr<const OffsetManager> offset_manager, const std::vector<Range<int32_t>> &protection, bool cdr,
    bool gdrom, const Options &options)
{
    bool errors = false;

    std::vector<State> state(CD_DATA_SIZE_SAMPLES);

    for(auto &se : toc.sessions)
    {
        uint32_t c2_sectors_last = 0;

        for(auto &t : se.tracks)
        {
            // skip empty tracks
            if(t.lba_end == t.lba_start)
                continue;

            bool data_track = t.control & (uint8_t)ChannelQ::Control::DATA;
            // lead-in/lead-out data tracks with errors are skipped, audio ones only for GD-ROM
            bool skip_allowed = optional_track(t.track_number) && (data_track || gdrom);
            bool track_errors = false;

            uint32_t skip_samples = 0;
            uint32_t c2_samples = 0;
            uint32_t skip_sectors = 0;
            uint32_t c2_sectors = 0;
            uint32_t c2_sectors_first = 0;

            auto lba_end = iso9660_trim_if_needed(ctx, t, scm_fs, offset_manager, options);

            for(int32_t lba = t.lba_start; lba < lba_end; ++lba)
            {
                if(sector_is_protected(lba, offset_manager, protection))
                    continue;

                uint32_t skip_count = 0;
                uint32_t c2_count = 0;
                read_entry(state_fs, (uint8_t *)state.data(), CD_DATA_SIZE_SAMPLES, lba - LBA_START, 1, -offset_manager->getOffset(lba), (uint8_t)State::ERROR_SKIP);
                for(auto const &s : state)
                {
                    if(s == State::ERROR_SKIP)
                        ++skip_count;
                    else if(s == State::ERROR_C2)
                        ++c2_count;
                }

                if(skip_count)
                {
                    skip_samples += skip_count;
                    ++skip_sectors;
                }

                if(c2_count)
                {
                    c2_samples += c2_count;
                    ++c2_sectors;
                    ++c2_sectors_last;
                }
                else
                {
                    // account for leading C2 errors if it's a continuation of trailing C2 errors from the previous track
                    if(c2_sectors_last <= options.cdr_error_threshold && c2_sectors_last > lba - t.lba_start)
                        c2_sectors_first = lba - t.lba_start;

                    c2_sectors_last = 0;
                }
            }

            // reset trailing C2 errors if above threshold
            if(c2_sectors_last > options.cdr_error_threshold)
                c2_sectors_last = 0;

            if(skip_sectors || c2_sectors)
                LOG("errors detected, track: {}, sectors: {{SKIP: {}, C2: {}}}, samples: {{SKIP: {}, C2: {}}}", toc.getTrackString(t.track_number), skip_sectors, c2_sectors, skip_samples, c2_samples);

            if(skip_sectors && !optional_track(t.track_number))
                track_errors = true;
            // lead-in/lead-out tracks start and end with a complete sector, skipped sectors inside are treated as C2 errors
            else if(skip_sectors || c2_sectors)
            {
                // CD-R specific checks, skippable lead-in/lead-out tracks follow the regular rule
                if(cdr && !skip_allowed)
                {
                    // lead-in/lead-out areas may have manufacturing defects
                    if(optional_track(t.track_number))
                        LOG("warning: CD-R lead-in/lead-out errors detected");
                    // data tracks may have leading/trailing C2 errors
                    else
                    {
                        if(c2_sectors_first)
                            LOG("warning: CD-R leading C2 errors detected (sectors: {})", c2_sectors_first);
                        if(c2_sectors_last)
                            LOG("warning: CD-R trailing C2 errors detected (sectors: {})", c2_sectors_last);

                        // make sure there are no extra C2 errors except leading/trailing
                        if(c2_sectors_first + c2_sectors_last != c2_sectors)
                            track_errors = true;
                    }
                }
                else
                    track_errors = true;
            }

            t.errors = track_errors;

            // skippable tracks never fail the split
            if(track_errors && !skip_allowed)
                errors = true;
        }
    }

    return errors;
}


void write_tracks(Context &ctx, const TOC &toc, std::fstream &scm_fs, std::fstream &state_fs, std::shared_ptr<const OffsetManager> offset_manager, const std::vector<Range<int32_t>> &protection,
    bool dreamcast, const Options &options)
{
    Scrambler scrambler;
    std::vector<uint8_t> sector(CD_DATA_SIZE);
    std::vector<uint8_t> sector_read(CD_DATA_SIZE);
    std::vector<State> state(CD_DATA_SIZE_SAMPLES);

    // discs with offset shift usually have some corruption in a couple of transitional sectors preventing normal descramble detection,
    // as everything is scrambled in this case, force descrambling
    bool force_descramble = offset_manager->isVariable() && !dreamcast;

    for(auto &s : toc.sessions)
    {
        for(auto &t : s.tracks)
        {
            // skip empty tracks
            if(t.lba_end == t.lba_start)
                continue;

            bool data_track = t.control & (uint8_t)ChannelQ::Control::DATA;

            std::string track_string = toc.getTrackString(t.track_number);
            bool lilo = t.track_number == 0x00 || t.track_number == bcd_decode(CD_LEADOUT_TRACK_NUMBER);
            bool patched_pid = false;

            // lead-in/lead-out tracks with errors are not created, the check stage already failed for those that are not skippable
            if(lilo && t.errors && !options.force_split)
                continue;

            // add session number to lead-in/lead-out track string to make filename unique
            if(lilo && toc.sessions.size() > 1)
                track_string = std::format("{}.{}", track_string, s.session_number);

            std::string track_name = std::format("{}{}.bin", options.image_name, toc.getTracksCount() > 1 || lilo ? std::format(" (Track {})", track_string) : "");

            if(std::filesystem::exists(std::filesystem::path(options.image_path) / track_name) && !options.overwrite)
                throw_line("file already exists ({})", track_name);

            std::fstream fs_bin(std::filesystem::path(options.image_path) / track_name, std::fstream::out | std::fstream::binary);
            if(!fs_bin.is_open())
                throw_line("unable to create file ({})", track_name);

            ROMEntry rom_entry(track_name);

            std::vector<std::pair<int32_t, int32_t>> descramble_errors;
            std::vector<std::pair<int32_t, int32_t>> discguard_repairs;

            auto lba_end = iso9660_trim_if_needed(ctx, t, scm_fs, offset_manager, options);

            for(int32_t lba = t.lba_start; lba < lba_end; ++lba)
            {
                bool generate_sector = false;

                if(!options.leave_unchanged)
                {
                    if(sector_is_protected(lba, offset_manager, protection))
                    {
                        generate_sector = true;
                    }
                    // still generate it if data has any errors
                    else
                    {
                        read_entry(state_fs, (uint8_t *)state.data(), CD_DATA_SIZE_SAMPLES, lba - LBA_START, 1, -offset_manager->getOffset(lba), (uint8_t)State::ERROR_SKIP);
                        generate_sector = std::any_of(state.begin(), state.end(), [](State s) { return s == State::ERROR_SKIP || s == State::ERROR_C2; });
                    }
                }

                // generate sector and fill it with fill byte (default: 0x55)
                if(generate_sector)
                {
                    // data
                    if(data_track)
                    {
                        // generate DiscGuard sectors (different drives can return non-deterministic errors for weak sectors)
                        if(ctx.discguard && lba >= ctx.discguard->first && lba < ctx.discguard->second)
                        {
                            read_entry(scm_fs, sector.data(), CD_DATA_SIZE, lba - LBA_START, 1, -offset_manager->getOffset(lba) * CD_SAMPLE_SIZE, 0);
                            sector_read = sector;

                            Sector &s = *(Sector *)sector.data();
                            memset(s.mode2.xa.form2.user_data, 0x00, sizeof(s.mode2.xa.form2.user_data));
                            scrambler.process(sector.data(), sector.data(), 0, sector.size());
                            memcpy(s.sync, CD_DATA_SYNC, sizeof(CD_DATA_SYNC));
                            s.mode2.xa.sub_header = { 0x00, 0x00, 0x20, 0x00 };
                            s.mode2.xa.sub_header_copy = s.mode2.xa.sub_header;
                            s.header.address = LBA_to_BCDMSF(lba);
                            s.header.mode = 2;

                            scrambler.process(sector_read.data(), sector_read.data(), 0, sector_read.size());
                            if(sector_read != sector)
                            {
                                if(discguard_repairs.empty() || discguard_repairs.back().second + 1 != lba)
                                    discguard_repairs.emplace_back(lba, lba);
                                else
                                    discguard_repairs.back().second = lba;
                            }
                        }
                        else
                        {
                            Sector &s = *(Sector *)sector.data();
                            memcpy(s.sync, CD_DATA_SYNC, sizeof(CD_DATA_SYNC));
                            s.header.address = LBA_to_BCDMSF(lba);
                            s.header.mode = t.data_mode;
                            memset(s.mode2.user_data, optional_track(t.track_number) ? 0x00 : options.skip_fill, sizeof(s.mode2.user_data));
                        }
                    }
                    // audio
                    else
                        memset(sector.data(), optional_track(t.track_number) ? 0x00 : options.skip_fill, sector.size());
                }
                else
                {
                    read_entry(scm_fs, sector.data(), CD_DATA_SIZE, lba - LBA_START, 1, -offset_manager->getOffset(lba) * CD_SAMPLE_SIZE, 0);

                    // data: needs unscramble
                    if(data_track)
                    {
                        bool success = true;
                        if(force_descramble)
                        {
                            // zeroed sectors are not scrambled, keep them as is, same as regular descramble
                            if(!is_zeroed(sector.data(), sector.size()))
                                scrambler.process(sector.data(), sector.data(), 0, sector.size());
                        }
                        else
                            success = scrambler.descramble(sector.data(), &lba);

                        if(success)
                        {
                            if(!options.leave_unchanged && !lilo && pid_patch(sector, t, lba) && !patched_pid)
                            {
                                patched_pid = true;
                                LOG("warning: removed postscribed ID (track: {})", track_name);
                            }
                        }
                        else
                        {
                            if(descramble_errors.empty() || descramble_errors.back().second + 1 != lba)
                                descramble_errors.emplace_back(lba, lba);
                            else
                                descramble_errors.back().second = lba;
                        }
                    }
                }

                rom_entry.update(sector.data(), sector.size());

                fs_bin.write((char *)sector.data(), sector.size());
                if(fs_bin.fail())
                    throw_line("write failed ({})", track_name);
            }

            for(auto const &d : descramble_errors)
            {
                if(d.first == d.second)
                    LOG("warning: descramble failed (LBA: {})", d.first);
                else
                    LOG("warning: descramble failed (LBA: [{} .. {}])", d.first, d.second);

                // DEBUG
                //                LOG("debug: scram offset: {:08X}", debug_get_scram_offset(d.first, write_offset));
            }

            for(auto const &d : discguard_repairs)
            {
                if(d.first == d.second)
                    LOG("DiscGuard sector repaired (LBA: {})", d.first);
                else
                    LOG("DiscGuard sectors repaired (LBA: [{} .. {}])", d.first, d.second);
            }

            if(lilo)
                ctx.dat_extra.emplace_back(rom_entry.xmlLine());
            else
                ctx.dat.emplace_back(rom_entry.xmlLine());
        }
    }
}


bool toc_mismatch(const TOC &toc, const TOC &qtoc)
{
    bool mismatch = false;

    std::set<std::string> tracks;

    std::map<std::string, const TOC::Session::Track *> toc_tracks;
    for(auto const &s : toc.sessions)
        for(auto const &t : s.tracks)
        {
            toc_tracks[toc.getTrackString(t.track_number)] = &t;
            tracks.insert(toc.getTrackString(t.track_number));
        }

    std::map<std::string, const TOC::Session::Track *> qtoc_tracks;
    for(auto const &s : qtoc.sessions)
        for(auto const &t : s.tracks)
        {
            qtoc_tracks[toc.getTrackString(t.track_number)] = &t;
            tracks.insert(toc.getTrackString(t.track_number));
        }

    for(auto const &t : tracks)
    {
        auto tt = toc_tracks.find(t);
        auto qt = qtoc_tracks.find(t);

        if(tt != toc_tracks.end() && qt != qtoc_tracks.end())
        {
            if(tt->second->control != qt->second->control)
            {
                mismatch = true;
                LOG("warning: TOC / QTOC mismatch, control (track: {}, control: {:04b} <=> {:04b})", t, tt->second->control, qt->second->control);
            }

            if(tt->second->lba_start != qt->second->lba_start)
            {
                mismatch = true;
                LOG("warning: TOC / QTOC mismatch, track index 00 (track: {}, LBA: {} <=> {})", t, tt->second->lba_start, qt->second->lba_start);
            }

            auto tt_size = tt->second->indices.size();
            auto qt_size = qt->second->indices.size();
            if(tt_size == qt_size)
            {
                if(tt_size && qt_size && tt->second->indices.front() != qt->second->indices.front())
                {
                    mismatch = true;
                    LOG("warning: TOC / QTOC mismatch, track index 01 (track: {}, LBA: {} <=> {})", t, tt->second->indices.front(), qt->second->indices.front());
                }
            }
            else
            {
                mismatch = true;
                LOG("warning: TOC / QTOC mismatch, track index size (track: {})", t);
            }

            if(tt->second->lba_end != qt->second->lba_end)
            {
                mismatch = true;
                LOG("warning: TOC / QTOC mismatch, track length (track: {}, LBA: {} <=> {})", t, tt->second->lba_end, qt->second->lba_end);
            }
        }
        else
        {
            if(tt == toc_tracks.end())
            {
                mismatch = true;
                LOG("warning: TOC / QTOC mismatch, nonexistent track in TOC (track: {})", t);
            }

            if(qt == qtoc_tracks.end())
            {
                mismatch = true;
                LOG("warning: TOC / QTOC mismatch, nonexistent track in QTOC (track: {})", t);
            }
        }
    }

    return mismatch;
}


std::vector<std::pair<int32_t, int32_t>> audio_get_toc_index0_ranges(const TOC &toc)
{
    std::vector<std::pair<int32_t, int32_t>> index0_ranges;

    for(auto &s : toc.sessions)
    {
        for(auto &t : s.tracks)
        {
            int32_t index0_end = t.indices.empty() ? t.lba_end : t.indices.front();
            if(index0_end > t.lba_start)
                index0_ranges.emplace_back(t.lba_start * (int32_t)CD_DATA_SIZE_SAMPLES, index0_end * (int32_t)CD_DATA_SIZE_SAMPLES);
        }
    }

    return index0_ranges;
}


// one pass over scrambled samples, collects silence ranges of each silence level and runs of consecutive data sectors found by sync
void analyze_scram_samples(std::vector<std::vector<std::pair<int32_t, int32_t>>> &silence_ranges, std::vector<SyncRecord> &sync_records, std::fstream &scm_fs, std::fstream &state_fs,
    uint32_t samples_count, uint16_t silence_threshold, uint32_t silence_samples_min)
{
    constexpr uint32_t BATCH_SIZE = CD_DATA_SIZE_SAMPLES * 1024;
    constexpr uint32_t SYNC_SIZE_SAMPLES = sizeof(CD_DATA_SYNC) / CD_SAMPLE_SIZE;

    std::vector<uint32_t> samples(BATCH_SIZE);
    std::vector<State> state(BATCH_SIZE);

    // a level is silent while the sample magnitude doesn't exceed it, so levels below the previous sample magnitude are not silent
    int silence_levels = silence_threshold + 1;
    int silence_level = 0;
    std::vector<int32_t> silence_start(silence_levels, -(int32_t)silence_samples_min);
    silence_ranges.assign(silence_levels, std::vector<std::pair<int32_t, int32_t>>());

    uint32_t sync_search = 0;

    for(uint32_t offset = 0; offset < samples_count; offset += BATCH_SIZE)
    {
        uint32_t size = std::min(BATCH_SIZE, samples_count - offset);
        read_entry(scm_fs, (uint8_t *)samples.data(), CD_SAMPLE_SIZE, offset, size, 0, 0);
        read_entry(state_fs, (uint8_t *)state.data(), sizeof(State), offset, size, 0, (uint8_t)State::ERROR_SKIP);

        for(uint32_t i = 0; i < size; ++i)
        {
            uint32_t position = offset + i;

            // only levels between the previous and the current sample magnitude change their state
            auto sample = (int16_t *)&samples[i];
            int magnitude = std::min(std::max(std::abs(sample[0]), std::abs(sample[1])), silence_levels);
            for(; silence_level < magnitude; ++silence_level)
                if(position - silence_start[silence_level] >= silence_samples_min)
                    silence_ranges[silence_level].emplace_back(silence_start[silence_level], position);
            for(; silence_level > magnitude; --silence_level)
                silence_start[silence_level - 1] = position;

            if(state[i] == State::ERROR_SKIP || state[i] == State::ERROR_C2)
                sync_search = 0;
            else if(sync_search < SYNC_SIZE_SAMPLES)
                sync_search = samples[i] == ((uint32_t *)CD_DATA_SYNC)[sync_search] ? sync_search + 1 : 0;
            else
            {
                MSF msf;
                Scrambler::process((uint8_t *)&msf, (uint8_t *)&samples[i], sizeof(CD_DATA_SYNC), sizeof(msf));

                SyncRecord record{ BCDMSF_to_LBA(msf), 1, sample_offset_a2r(position - SYNC_SIZE_SAMPLES) };

                // a sector that continues the address flow of the last record extends it
                bool extend = false;
                if(!sync_records.empty())
                {
                    auto &b = sync_records.back();

                    uint32_t offset_diff = record.sample_offset - b.sample_offset;
                    int32_t range_diff = record.lba - b.lba;
                    extend = range_diff * CD_DATA_SIZE_SAMPLES == offset_diff;
                    if(extend)
                        b.count = range_diff + 1;
                }
                if(!extend)
                    sync_records.push_back(record);

                sync_search = 0;
            }
        }
    }

    // every level ends with its trailing silence, leading and trailing silence are unbounded
    int32_t base = LBA_START * CD_DATA_SIZE_SAMPLES;
    for(int i = 0; i < silence_levels; ++i)
    {
        auto &ranges = silence_ranges[i];

        ranges.emplace_back(i < silence_level ? samples_count : silence_start[i], 0);
        for(auto &r : ranges)
        {
            r.first += base;
            r.second += base;
        }
        ranges.front().first = std::numeric_limits<int32_t>::min();
        ranges.back().second = std::numeric_limits<int32_t>::max();
    }
}


uint16_t disc_offset_by_silence(std::vector<std::pair<int32_t, int32_t>> &offset_ranges, const std::vector<std::pair<int32_t, int32_t>> &index0_ranges,
    const std::vector<std::vector<std::pair<int32_t, int32_t>>> &silence_ranges)
{
    for(uint16_t t = 0; t < silence_ranges.size(); ++t)
    {
        auto &silence_range = silence_ranges[t];

        for(int32_t sample_offset = -OFFSET_DEVIATION_MAX; sample_offset <= (int32_t)OFFSET_DEVIATION_MAX; ++sample_offset)
        {
            bool match = true;

            uint32_t cache_i = 0;
            for(auto const &r : index0_ranges)
            {
                bool found = false;

                std::pair<int32_t, int32_t> ir(r.first + sample_offset, r.second + sample_offset);

                for(uint32_t i = cache_i; i < silence_range.size(); ++i)
                {
                    bool ahead = ir.first >= silence_range[i].first;
                    if(ahead)
                        cache_i = i;

                    if(ahead && ir.second <= silence_range[i].second)
                    {
                        found = true;
                        break;
                    }

                    if(ir.second < silence_range[i].first)
                        break;
                }

                if(!found)
                {
                    match = false;
                    break;
                }
            }

            if(match)
            {
                if(offset_ranges.empty())
                {
                    offset_ranges.emplace_back(sample_offset, sample_offset);
                }
                else
                {
                    if(offset_ranges.back().second + 1 == sample_offset)
                        offset_ranges.back().second = sample_offset;
                    else
                        offset_ranges.emplace_back(sample_offset, sample_offset);
                }
            }
        }

        if(!offset_ranges.empty())
            return t;
    }

    return silence_ranges.size();
}


int32_t disc_offset_by_overlap(const TOC &toc, std::fstream &scm_fs, int32_t write_offset_data)
{
    int32_t write_offset = std::numeric_limits<int32_t>::max();

    for(auto &s : toc.sessions)
    {
        for(uint32_t t = 1; t < s.tracks.size(); ++t)
        {
            auto &t1 = s.tracks[t - 1];
            auto &t2 = s.tracks[t];

            if(t1.control & (uint8_t)ChannelQ::Control::DATA && !(t2.control & (uint8_t)ChannelQ::Control::DATA))
            {
                static constexpr uint32_t OVERLAP_COUNT = 10;

                uint32_t sectors_to_check = std::min(std::min((uint32_t)(t1.lba_end - t1.lba_start), (uint32_t)(t2.lba_end - t2.lba_start)), OVERLAP_COUNT);

                std::vector<uint32_t> t1_samples(sectors_to_check * CD_DATA_SIZE_SAMPLES);
                read_entry(scm_fs, (uint8_t *)t1_samples.data(), CD_DATA_SIZE, (t1.lba_end - sectors_to_check) - LBA_START, sectors_to_check, -write_offset_data * CD_SAMPLE_SIZE, 0);

                std::vector<uint32_t> t2_samples(sectors_to_check * CD_DATA_SIZE_SAMPLES);
                read_entry(scm_fs, (uint8_t *)t2_samples.data(), CD_DATA_SIZE, t2.lba_start - LBA_START, sectors_to_check, 0 * CD_SAMPLE_SIZE, 0);

                Scrambler scrambler;
                for(uint32_t i = 0; i < sectors_to_check; ++i)
                {
                    uint8_t *s = (uint8_t *)t1_samples.data() + i * CD_DATA_SIZE;
                    scrambler.process(s, s, 0, CD_DATA_SIZE);
                }

                for(auto it = t1_samples.begin(); it != t1_samples.end(); ++it)
                {
                    if(std::equal(it, t1_samples.end(), t2_samples.begin()))
                    {
                        write_offset = t1_samples.end() - it;
                        break;
                    }
                }

                break;
            }
        }

        if(write_offset != std::numeric_limits<int32_t>::max())
            break;
    }

    return write_offset;
}


int32_t find_non_zero_data_offset(std::fstream &scm_fs, std::fstream &state_fs, int32_t sample_offset_start, int32_t sample_offset_end)
{
    bool reverse = sample_offset_end < sample_offset_start;

    Scrambler scrambler;

    std::vector<State> state(CD_DATA_SIZE_SAMPLES);

    int32_t step = (reverse ? -1 : 1) * CD_DATA_SIZE_SAMPLES;
    if(reverse)
    {
        sample_offset_start += step;
        sample_offset_end += step;
    }

    int32_t sample_offset = sample_offset_start;
    for(; sample_offset != sample_offset_end; sample_offset += step)
    {
        read_entry(state_fs, (uint8_t *)state.data(), sizeof(State), sample_offset_r2a(sample_offset), CD_DATA_SIZE_SAMPLES, 0, (uint8_t)State::ERROR_SKIP);

        // skip all incomplete / erroneous sectors
        bool skip = false;
        for(auto const &s : state)
            if(s == State::ERROR_SKIP || s == State::ERROR_C2)
            {
                skip = true;
                break;
            }
        if(skip)
            continue;

        Sector sector;
        auto data = (uint8_t *)&sector;
        uint32_t data_size = sizeof(sector);

        read_entry(scm_fs, data, CD_SAMPLE_SIZE, sample_offset_r2a(sample_offset), CD_DATA_SIZE_SAMPLES, 0, 0);
        scrambler.process(data, data, 0, data_size);

        if(sector.header.mode == 0)
        {
            data = sector.mode2.user_data;
            data_size = MODE0_DATA_SIZE;
        }
        else if(sector.header.mode == 1)
        {
            data = sector.mode1.user_data;
            data_size = FORM1_DATA_SIZE;
        }
        else if(sector.header.mode == 2)
        {
            if(sector.mode2.xa.sub_header.submode & (uint8_t)CDXAMode::FORM2)
            {
                data = sector.mode2.xa.form2.user_data;
                data_size = FORM2_DATA_SIZE;
            }
            else
            {
                data = sector.mode2.xa.form1.user_data;
                data_size = FORM1_DATA_SIZE;
            }
        }

        if(!is_zeroed(data, data_size))
            break;
    }

    return sample_offset - (reverse ? step : 0);
}


uint32_t find_non_zero_range(std::fstream &scm_fs, std::fstream &state_fs, int32_t lba_start, int32_t lba_end, std::shared_ptr<const OffsetManager> offset_manager, bool data_track, bool reverse)
{
    int32_t step = 1;
    if(reverse)
    {
        std::swap(lba_start, lba_end);
        --lba_start;
        --lba_end;
        step = -1;
    }

    Scrambler scrambler;

    int32_t lba = lba_start;
    for(; lba != lba_end; lba += step)
    {
        std::vector<uint8_t> sector(CD_DATA_SIZE);
        read_entry(scm_fs, sector.data(), CD_DATA_SIZE, lba - LBA_START, 1, -offset_manager->getOffset(lba) * CD_SAMPLE_SIZE, 0);

        std::vector<State> state(CD_DATA_SIZE_SAMPLES);
        read_entry(state_fs, (uint8_t *)state.data(), CD_DATA_SIZE_SAMPLES, lba - LBA_START, 1, -offset_manager->getOffset(lba), (uint8_t)State::ERROR_SKIP);

        // skip all incomplete / erroneous sectors
        bool skip = false;
        for(auto const &s : state)
            if(s == State::ERROR_SKIP || s == State::ERROR_C2)
            {
                skip = true;
                break;
            }
        if(skip)
            continue;

        auto data = (uint32_t *)sector.data();
        uint64_t data_size = sector.size();
        if(data_track)
        {
            scrambler.descramble(sector.data(), &lba);

            auto s = (Sector *)sector.data();
            if(s->header.mode == 0)
            {
                data = (uint32_t *)s->mode2.user_data;
                data_size = MODE0_DATA_SIZE;
            }
            else if(s->header.mode == 1)
            {
                data = (uint32_t *)s->mode1.user_data;
                data_size = FORM1_DATA_SIZE;
            }
            else if(s->header.mode == 2)
            {
                if(s->mode2.xa.sub_header.submode & (uint8_t)CDXAMode::FORM2)
                {
                    data = (uint32_t *)s->mode2.xa.form2.user_data;
                    data_size = FORM2_DATA_SIZE;
                }
                else
                {
                    data = (uint32_t *)s->mode2.xa.form1.user_data;
                    data_size = FORM1_DATA_SIZE;
                }
            }
        }
        data_size /= sizeof(uint32_t);

        if(!is_zeroed(data, data_size))
            break;
    }

    return reverse ? lba - lba_end : lba_end - lba;
}


bool state_errors_in_range(std::fstream &state_fs, std::pair<int32_t, int32_t> nonzero_data_range)
{
    std::vector<State> state(CD_DATA_SIZE_SAMPLES * 1024);

    bool interrupted = batch_process_range<int32_t>(nonzero_data_range, state.size(),
        [&state_fs, &state](int32_t offset, int32_t size) -> bool
        {
            read_entry(state_fs, (uint8_t *)state.data(), sizeof(State), sample_offset_r2a(offset), size, 0, (uint8_t)State::ERROR_SKIP);

            return std::any_of(state.begin(), state.begin() + size, [](State s) { return s == State::ERROR_SKIP || s == State::ERROR_C2; });
        });

    return interrupted;
}


std::string calculate_universal_hash(std::fstream &scm_fs, std::pair<int32_t, int32_t> nonzero_data_range)
{
    SHA1 bh_sha1;

    std::vector<uint32_t> samples(10 * CHUNK_1MB); // 10Mb chunk
    batch_process_range<int32_t>(nonzero_data_range, samples.size(),
        [&scm_fs, &samples, &bh_sha1](int32_t offset, int32_t size) -> bool
        {
            read_entry(scm_fs, (uint8_t *)samples.data(), CD_SAMPLE_SIZE, offset - LBA_START * CD_DATA_SIZE_SAMPLES, size, 0, 0);
            bh_sha1.update((uint8_t *)samples.data(), size * sizeof(uint32_t));

            return false;
        });

    return bh_sha1.final();
}


int32_t sample_offset_to_write_offset(int32_t scram_sample_offset, int32_t lba)
{
    return scram_sample_offset - lba * CD_DATA_SIZE_SAMPLES;
}


// returns true if the write offsets of two records differ by less than the maximum offset shift
bool disc_offset_records_in_flow(const SyncRecord &r1, const SyncRecord &r2)
{
    int32_t offset_diff = sample_offset_to_write_offset(r1.sample_offset, r1.lba) - sample_offset_to_write_offset(r2.sample_offset, r2.lba);

    return (uint32_t)std::abs(offset_diff) < OFFSET_SHIFT_MAX_SECTORS * CD_DATA_SIZE_SAMPLES;
}


// sets the record LBA that brings its write offset nearest to the write offset of the reference record
void disc_offset_derive_record_lba(SyncRecord &record, const SyncRecord &reference)
{
    record.lba = sample_to_lba(record.sample_offset + (int32_t)CD_DATA_SIZE_SAMPLES / 2, sample_offset_to_write_offset(reference.sample_offset, reference.lba));
}


void disc_offset_normalize_records(std::vector<SyncRecord> &records, std::fstream &scm_fs, std::fstream &state_fs, const Options &options)
{
    // proactively erase false sync frames (if that ever happens)
    for(auto it = records.begin(); it != records.end();)
    {
        if(it->count == 1)
            it = records.erase(it);
        else
            ++it;
    }

    if(records.empty())
        return;

    // program area address flow starts at the record nearest to its position and extends both ways over records that continue it
    auto anchor = std::min_element(records.begin(), records.end(), [](const SyncRecord &r1, const SyncRecord &r2)
        { return std::abs(sample_offset_to_write_offset(r1.sample_offset, r1.lba)) < std::abs(sample_offset_to_write_offset(r2.sample_offset, r2.lba)); });
    uint32_t flow_start = anchor - records.begin();
    uint32_t flow_end = flow_start + 1;
    std::vector<bool> flow(records.size(), false);
    flow[flow_start] = true;
    for(uint32_t i = flow_start; i; --i)
        if(disc_offset_records_in_flow(records[i - 1], records[flow_start]))
        {
            flow_start = i - 1;
            flow[flow_start] = true;
        }
    for(uint32_t i = flow_end; i < records.size(); ++i)
        if(disc_offset_records_in_flow(records[i], records[flow_end - 1]))
        {
            flow[i] = true;
            flow_end = i + 1;
        }

    // a record outside the flow (lead-in) takes its LBA from the record that follows it
    for(uint32_t i = flow_end - 1; i; --i)
        if(!flow[i - 1])
            disc_offset_derive_record_lba(records[i - 1], records[i]);

    // nothing in the flow follows the trailing records, use the preceding one
    for(uint32_t i = flow_end; i < records.size(); ++i)
        disc_offset_derive_record_lba(records[i], records[i - 1]);

    // merge offset groups
    for(bool merge = true; merge;)
    {
        merge = false;
        for(uint32_t i = 0; i + 1 < records.size(); ++i)
        {
            uint32_t offset_diff = records[i + 1].sample_offset - records[i].sample_offset;

            bool m = false;
            if(options.offset_shift_relocate)
            {
                int32_t range_diff = records[i + 1].lba - records[i].lba;
                m = range_diff * CD_DATA_SIZE_SAMPLES == offset_diff;
            }
            else
            {
                m = !(offset_diff % CD_DATA_SIZE_SAMPLES);
            }

            if(m)
            {
                records[i].count += records[i + 1].count;
                records.erase(records.begin() + i + 1);

                merge = true;
                break;
            }
        }
    }

    // shrink gaps between transitional sectors
    std::vector<uint8_t> data(CD_DATA_SIZE);
    for(uint32_t i = 0; i + 1 < records.size(); ++i)
    {
        auto &l = records[i];
        auto &r = records[i + 1];

        // skip aligned sectors
        uint32_t offset_diff = r.sample_offset - l.sample_offset;
        if(!(offset_diff % CD_DATA_SIZE_SAMPLES))
            continue;

        int32_t offset = sample_offset_to_write_offset(r.sample_offset, r.lba);
        uint32_t count = 0;
        for(int32_t lba = r.lba - 1; lba >= l.lba + l.count; --lba)
        {
            read_entry(scm_fs, data.data(), CD_DATA_SIZE, lba - LBA_START, 1, -offset * CD_SAMPLE_SIZE, 0);
            auto sync_diff = diff_bytes_count(data.data(), CD_DATA_SYNC, sizeof(CD_DATA_SYNC));
            if(sync_diff <= OFFSET_SHIFT_SYNC_TOLERANCE)
                ++count;
            else
                break;
        }

        if(count)
        {
            r.lba -= count;
            r.sample_offset -= count * CD_DATA_SIZE_SAMPLES;
        }
    }
}


void cue_process(std::string_view sheet_name, const TOC &toc, uint32_t cd_text_index, bool dreamcast, const Options &options)
{
    if(std::filesystem::exists(std::filesystem::path(options.image_path) / sheet_name) && !options.overwrite)
        throw_line("file already exists ({})", sheet_name);

    std::fstream fs(std::filesystem::path(options.image_path) / sheet_name, std::fstream::out);
    if(!fs.is_open())
        throw_line("unable to create file ({})", sheet_name);
    toc.printCUE(fs, options.image_name, cd_text_index, dreamcast, false);

    LOG("CUE [{}]:", sheet_name);
    std::stringstream ss;
    toc.printCUE(ss, options.image_name, cd_text_index, dreamcast, true);
    std::string line;
    while(std::getline(ss, line))
        LOG("{}", line);
    LOG("");
}


std::span<const FULL_TOC_Descriptor> full_toc_descriptors(const std::vector<uint8_t> &full_toc_buffer)
{
    if(full_toc_buffer.size() < sizeof(CMD_ParameterListHeader))
        return std::span<const FULL_TOC_Descriptor>();

    return std::span((const FULL_TOC_Descriptor *)(full_toc_buffer.data() + sizeof(CMD_ParameterListHeader)), (full_toc_buffer.size() - sizeof(CMD_ParameterListHeader)) / sizeof(FULL_TOC_Descriptor));
}


// bleem! for Dreamcast discs spell BLEEMDC across MSF, ZERO and PMSF of FULL TOC ADR 5 point B2
bool bleem_detect(const std::vector<uint8_t> &full_toc_buffer)
{
    constexpr std::string_view MAGIC("BLEEMDC");

    for(const auto &d : full_toc_descriptors(full_toc_buffer))
        if(d.adr == 5 && !d.tno && d.point == 0xB2 && std::string_view((const char *)&d + offsetof(FULL_TOC_Descriptor, msf), MAGIC.size()) == MAGIC)
            return true;

    return false;
}


// the first lead-out Q of the range that sits at its own address, a misplaced image has none
int32_t bleem_leadout(const std::vector<ChannelQ> &subq, int32_t lba_from, int32_t lba_to)
{
    for(int32_t lba = lba_from; lba < lba_to && lba - LBA_START < (int32_t)subq.size(); ++lba)
    {
        const auto &q = subq[lba - LBA_START];
        if(q.isValid() && q.adr == 1 && q.mode1.tno == CD_LEADOUT_TRACK_NUMBER && BCDMSF_to_LBA(q.mode1.a_msf) == lba)
            return lba - (BCDMSF_to_LBA(q.mode1.msf) - MSF_LBA_SHIFT);
    }

    throw_line("lead-out not found (session: 2)");
}


// the lead-ins declare fake track points and a session 2 lead-out far ahead of the real one, and the session 3 track reuses the session 2 track number
TOC bleem_toc(const std::vector<uint8_t> &full_toc_buffer, const std::vector<ChannelQ> &subq)
{
    constexpr uint32_t SESSIONS_COUNT = 3;

    TOC toc(full_toc_buffer, true);
    if(toc.sessions.size() != SESSIONS_COUNT)
        throw_line("unexpected bleem! session count (sessions: {})", toc.sessions.size());

    uint32_t first_track = 0;
    uint32_t last_track = 0;
    for(const auto &d : full_toc_descriptors(full_toc_buffer))
        if(d.session_number == 2 && d.adr == 1)
        {
            if(d.point == 0xA0)
                first_track = d.p_msf[0];
            else if(d.point == 0xA1)
                last_track = d.p_msf[0];
        }

    uint32_t leadout_track = bcd_decode(CD_LEADOUT_TRACK_NUMBER);
    auto &tracks = toc.sessions[1].tracks;
    std::erase_if(tracks, [first_track, last_track, leadout_track](const auto &t) { return t.track_number != leadout_track && (t.track_number < first_track || t.track_number > last_track); });
    if(tracks.size() < 2 || tracks.back().track_number != leadout_track)
        throw_line("unexpected bleem! session 2 tracks (count: {})", tracks.size());

    auto &session3_tracks = toc.sessions[2].tracks;
    if(session3_tracks.size() != 2)
        throw_line("unexpected bleem! session 3 tracks (count: {})", session3_tracks.size());
    session3_tracks.front().track_number = last_track + 1;

    // the search stops at session 3, which has a lead-out of its own
    auto &leadout = tracks.back();
    leadout.lba_start = bleem_leadout(subq, tracks.front().lba_start, session3_tracks.front().lba_start);
    leadout.lba_end = leadout.lba_start;
    leadout.indices.assign(1, leadout.lba_start);

    return toc;
}


enum class BleemSector : uint8_t
{
    READABLE,
    FILLER,
    UNREADABLE
};


// shortcut: only zeroed and mode 2 form 1 sectors count as readable, extend when a bleem! disc carries other sector types
BleemSector bleem_classify_sector(int32_t lba, std::fstream &scm_fs, std::fstream &state_fs, std::shared_ptr<const OffsetManager> offset_manager)
{
    constexpr uint8_t FILLER_BYTE = 0x59;

    std::vector<State> state(CD_DATA_SIZE_SAMPLES);
    read_entry(state_fs, (uint8_t *)state.data(), CD_DATA_SIZE_SAMPLES, lba - LBA_START, 1, -offset_manager->getOffset(lba), (uint8_t)State::ERROR_SKIP);
    if(std::any_of(state.begin(), state.end(), [](State s) { return s == State::ERROR_SKIP || s == State::ERROR_C2; }))
        return BleemSector::UNREADABLE;

    std::vector<uint8_t> data(CD_DATA_SIZE);
    read_entry(scm_fs, data.data(), CD_DATA_SIZE, lba - LBA_START, 1, -offset_manager->getOffset(lba) * CD_SAMPLE_SIZE, 0);
    if(is_zeroed(data.data(), data.size()))
        return BleemSector::READABLE;
    if(std::all_of(data.begin(), data.end(), [](uint8_t b) { return b == FILLER_BYTE; }))
        return BleemSector::FILLER;

    Scrambler::process(data.data(), data.data(), 0, data.size());
    const auto &sector = *(const Sector *)data.data();
    bool valid = !memcmp(sector.sync, CD_DATA_SYNC, sizeof(CD_DATA_SYNC)) && sector.header.mode == 2 && !(sector.mode2.xa.sub_header.submode & (uint8_t)CDXAMode::FORM2)
              && EDC().update((const uint8_t *)&sector.mode2.xa.sub_header, offsetof(Sector, mode2.xa.form1.edc) - offsetof(Sector, mode2.xa.sub_header)).final() == sector.mode2.xa.form1.edc;

    return valid ? BleemSector::READABLE : BleemSector::UNREADABLE;
}


// every unreadable hole of a bleem! disc is followed by a filler run that starts FILLER_DISTANCE sectors after the hole start, and a read
// resumes at a different sector after a hole every time, so everything from a hole start to its filler is void along with the filler runs
std::vector<bool> bleem_void_sectors(const std::vector<BleemSector> &sectors)
{
    constexpr int32_t FILLER_DISTANCE = 167;

    int32_t count = sectors.size();

    std::vector<bool> void_sectors(count);
    for(int32_t i = 0; i < count; ++i)
        void_sectors[i] = sectors[i] != BleemSector::READABLE;

    for(int32_t i = 1; i < count; ++i)
    {
        if(sectors[i] == sectors[i - 1] || sectors[i] == BleemSector::READABLE)
            continue;

        // a run start is a hole start only where the sector count leading to it is not disturbed by an earlier hole
        int32_t hole_start = count;
        if(sectors[i] == BleemSector::FILLER)
        {
            if(sectors[i - 1] == BleemSector::READABLE)
                hole_start = i - FILLER_DISTANCE;
        }
        else
        {
            int32_t before = i - 1;
            while(before && sectors[before] == BleemSector::FILLER)
                --before;
            if(sectors[before] == BleemSector::READABLE)
                hole_start = i;
        }

        for(int32_t j = std::max(hole_start, 0); j < std::min(hole_start + FILLER_DISTANCE, count); ++j)
            void_sectors[j] = true;
    }

    return void_sectors;
}


void bleem_protect_track(std::vector<Range<int32_t>> &protection, const TOC::Session::Track &t, std::fstream &scm_fs, std::fstream &state_fs, std::shared_ptr<const OffsetManager> offset_manager)
{
    std::vector<BleemSector> sectors;
    for(int32_t lba = t.lba_start; lba < t.lba_end; ++lba)
        sectors.push_back(bleem_classify_sector(lba, scm_fs, state_fs, offset_manager));

    auto void_sectors = bleem_void_sectors(sectors);

    LOG("bleem! void ranges: ");
    int32_t count = void_sectors.size();
    for(int32_t i = 0; i < count;)
    {
        int32_t end = i + 1;
        if(void_sectors[i])
        {
            while(end < count && void_sectors[end])
                ++end;

            int32_t lba = t.lba_start + i;
            int32_t lba_last = t.lba_start + end - 1;
            insert_range(protection, { lba_to_sample(lba, offset_manager->getOffset(lba)), lba_to_sample(lba_last + 1, offset_manager->getOffset(lba_last)) });
            LOG("  LBA: [{:6} .. {:6}), count: {:6}", lba, lba_last + 1, end - i);
        }
        i = end;
    }
    LOG("");
}


export void redumper_split_cd(Context &ctx, Options &options)
{
    auto image_prefix = (std::filesystem::path(options.image_path) / options.image_name).string();

    std::filesystem::path scm_path(image_prefix + ".scram");
    std::filesystem::path sub_path(image_prefix + ".subcode");
    std::filesystem::path state_path(image_prefix + ".state");
    std::filesystem::path toc_path(image_prefix + ".toc");
    std::filesystem::path fulltoc_path(image_prefix + ".fulltoc");
    std::filesystem::path cdtext_path(image_prefix + ".cdtext");
    std::filesystem::path atip_path(image_prefix + ".atip");
    std::filesystem::path pma_path(image_prefix + ".pma");

    std::fstream scm_fs(scm_path, std::fstream::in | std::fstream::binary);
    if(!scm_fs.is_open())
        throw_line("unable to open file ({})", scm_path.filename().string());

    std::fstream state_fs(state_path, std::fstream::in | std::fstream::binary);
    if(!state_fs.is_open())
        throw_line("unable to open file ({})", state_path.filename().string());

    bool cdr = std::filesystem::exists(atip_path) || std::filesystem::exists(pma_path);

    std::vector<uint8_t> toc_buffer = read_vector(toc_path);
    std::vector<uint8_t> full_toc_buffer;
    if(std::filesystem::exists(fulltoc_path))
        full_toc_buffer = read_vector(fulltoc_path);

    auto toc = toc_choose(toc_buffer, full_toc_buffer);

    // a bleem! disc declares a fake TOC, the real one needs the subchannel loaded below
    bool bleem = bleem_detect(full_toc_buffer);
    if(bleem)
    {
        LOG("bleem! disc detected");
        LOG("");
    }

    // detect dreamcast dump, dreamcast: HD area TOC reconstructed from IP.BIN, gdrom: GD-ROM layout for CUE output
    bool dreamcast = false;
    bool gdrom = false;
    if(auto &t = toc.sessions.front().tracks.front(); t.control & (uint8_t)ChannelQ::Control::DATA)
    {
        int32_t track1_end = toc.sessions.front().tracks[1].lba_start;

        if(auto sd_write_offset = track_offset_by_sync(t.lba_start, track1_end, state_fs, scm_fs); sd_write_offset)
        {
            uint32_t file_offset = (t.indices.front() - LBA_START) * CD_DATA_SIZE + *sd_write_offset * CD_SAMPLE_SIZE;
            auto form1_reader = std::make_unique<Image_SCRAM_Reader>(scm_fs, file_offset, track1_end - t.indices.front());

            if(auto system_area = iso9660::Browser::readSystemArea(form1_reader.get()); dreamcast::detect(system_area))
            {
                if(toc.sessions.size() == 1)
                {
                    if(auto hd_write_offset = track_offset_by_sync(dreamcast::IP_BIN_LBA, dreamcast::IP_BIN_LBA + iso9660::SYSTEM_AREA_SIZE, state_fs, scm_fs); hd_write_offset)
                    {
                        std::vector<uint8_t> sector(CD_DATA_SIZE);
                        read_entry(scm_fs, sector.data(), CD_DATA_SIZE, dreamcast::IP_BIN_LBA - LBA_START, 1, -*hd_write_offset * CD_SAMPLE_SIZE, 0);
                        Scrambler scrambler;
                        scrambler.process(sector.data(), sector.data(), 0, sector.size());

                        dreamcast::update_toc(toc, sector);
                        dreamcast = true;
                        gdrom = true;
                    }
                }
                // HD area session reported in TOC by the drive
                else if(auto &hd_track = toc.sessions.back().tracks.front(); toc.sessions.size() == 2 && !hd_track.indices.empty() && hd_track.indices.front() == dreamcast::IP_BIN_LBA)
                    gdrom = true;

                if(gdrom)
                {
                    LOG("dreamcast: GD-ROM dump detected");
                    LOG("");
                }
            }
        }
    }

    // preload subchannel P/Q
    uint32_t subcode_sectors_count = check_file(sub_path, CD_SUBCODE_SIZE);
    std::vector<uint8_t> subp;
    std::vector<ChannelQ> subq;
    if(std::filesystem::exists(sub_path))
    {
        std::vector<ChannelP> subp_raw;
        subcode_load_subpq(subp_raw, subq, sub_path);

        // before the correction, which extends the lead-out Q back over the unreadable gap in front of it
        if(bleem)
            toc = bleem_toc(full_toc_buffer, subq);

        LOG_F("correcting P... ");
        subp = subcode_correct_subp(subp_raw.data(), subcode_sectors_count);
        LOG("done");

        LOG_F("correcting Q... ");
        if(!subcode_correct_subq(subq.data(), subcode_sectors_count))
            subq.clear();
        LOG("done");
        LOG("");
    }
    else if(bleem)
        throw_line("subchannel data is not available (bleem! disc)");

    if(subq.empty())
    {
        LOG("warning: subchannel data is not available, generating TOC index 0 entries");
        toc.generateIndex0();
    }
    else
        toc.updateQ(subq.data(), subp.data(), subcode_sectors_count, LBA_START, options.legacy_subs);

    LOG("final TOC:");
    print_toc(toc);
    LOG("");

    if(!subq.empty())
    {
        TOC qtoc(subq.data(), subcode_sectors_count, LBA_START);

        // compare TOC and QTOC
        if(toc_mismatch(toc, qtoc))
        {
            LOG("");
            LOG("final QTOC:");
            print_toc(qtoc);
            LOG("");
        }

        if(options.force_qtoc)
        {
            toc = qtoc;
            LOG("warning: split is performed by QTOC");
            LOG("");
        }

        toc.updateMCN(subq.data(), subcode_sectors_count);
    }

    // CD-TEXT
    if(std::filesystem::exists(cdtext_path))
    {
        std::vector<uint8_t> cdtext_buffer = read_vector(cdtext_path);

        if(!toc.updateCDTEXT(cdtext_buffer))
            LOG("warning: failed to parse CD-TEXT data");
    }

    auto index0_ranges = audio_get_toc_index0_ranges(toc);

    uint32_t samples_min = std::numeric_limits<uint32_t>::max();
    std::for_each(index0_ranges.begin(), index0_ranges.end(), [&samples_min](const std::pair<int32_t, int32_t> &r) { samples_min = std::min(samples_min, (uint32_t)(r.second - r.first)); });

    std::vector<std::vector<std::pair<int32_t, int32_t>>> silence_ranges;
    std::vector<SyncRecord> sync_records;

    LOG_F("analyzing... ");
    auto analysis_time_start = std::chrono::high_resolution_clock::now();
    analyze_scram_samples(silence_ranges, sync_records, scm_fs, state_fs, std::filesystem::file_size(scm_path) / CD_SAMPLE_SIZE, options.audio_silence_threshold, samples_min);
    auto analysis_time_stop = std::chrono::high_resolution_clock::now();
    LOG("done (time: {}s)", std::chrono::duration_cast<std::chrono::seconds>(analysis_time_stop - analysis_time_start).count());
    LOG("");

    std::pair<int32_t, int32_t> nonzero_toc_range(toc.sessions.front().tracks.front().lba_start * CD_DATA_SIZE_SAMPLES, toc.sessions.back().tracks.back().lba_start * CD_DATA_SIZE_SAMPLES);
    auto nonzero_data_range = std::pair(silence_ranges.front().front().second, silence_ranges.front().back().first);

    std::vector<std::pair<int32_t, int32_t>> offsets;

    // data track
    if(offsets.empty())
    {
        bool data_track = false;
        for(auto const &o : sync_records)
            if(o.count >= CD_PREGAP_SIZE)
            {
                data_track = true;
                break;
            }

        if(data_track)
        {
            LOG("data disc detected, offset configuration: ");
            for(auto const &o : sync_records)
            {
                MSF msf = LBA_to_BCDMSF(o.lba);
                LOG("  LBA: {:6} -> {:6}, MSF: {:02X}:{:02X}:{:02X}, count: {:6}, offset: {:+}", o.sample_offset / (int32_t)CD_DATA_SIZE_SAMPLES, o.lba, msf.m, msf.s, msf.f, o.count,
                    sample_offset_to_write_offset(o.sample_offset, o.lba));
            }
            LOG("");

            disc_offset_normalize_records(sync_records, scm_fs, state_fs, options);

            for(auto const &r : sync_records)
                offsets.emplace_back(r.lba, sample_offset_to_write_offset(r.sample_offset, r.lba));

            // align non-zero data range to data sector boundary and truncate leading / trailing empty sectors
            {
                auto const &f = sync_records.front();
                if(f.sample_offset - nonzero_data_range.first < CD_DATA_SIZE_SAMPLES)
                {
                    int32_t sample_offset_end = f.sample_offset + f.count * CD_DATA_SIZE_SAMPLES;
                    nonzero_data_range.first = find_non_zero_data_offset(scm_fs, state_fs, f.sample_offset, sample_offset_end);
                }

                auto const &b = sync_records.back();
                int32_t sample_offset_start = b.sample_offset + b.count * CD_DATA_SIZE_SAMPLES;
                if(nonzero_data_range.second - sample_offset_start < CD_DATA_SIZE_SAMPLES)
                    nonzero_data_range.second = find_non_zero_data_offset(scm_fs, state_fs, sample_offset_start, b.sample_offset);
            }
        }
    }

    LOG("non-zero  TOC sample range: [{:+9} .. {:+9}]", nonzero_toc_range.first, nonzero_toc_range.second);
    LOG("non-zero data sample range: [{:+9} .. {:+9}]", nonzero_data_range.first, nonzero_data_range.second);

    if(state_errors_in_range(state_fs, nonzero_data_range))
        LOG("warning: non-zero data range is not continuous, skipping Universal Hash calculation");
    else
        LOG("Universal Hash (SHA-1): {}", calculate_universal_hash(scm_fs, nonzero_data_range));
    LOG("");

    if(options.force_offset)
    {
        offsets.clear();
        offsets.emplace_back(0, *options.force_offset);
    }

    // Atari Jaguar CD
    if(offsets.empty() && toc.sessions.size() == 2 && !(toc.sessions.back().tracks.front().control & (uint8_t)ChannelQ::Control::DATA))
    {
        auto &t = toc.sessions.back().tracks.front();

        if(!t.indices.empty())
        {
            constexpr std::string_view atari_magic("TAIRTAIR");
            int32_t byte_offset = byte_offset_by_magic(t.indices.front() - 1, t.indices.front() + 1, state_fs, scm_fs, std::vector<uint8_t>(atari_magic.begin(), atari_magic.end()));
            if(byte_offset != std::numeric_limits<int32_t>::max())
            {
                byte_offset -= sizeof(uint16_t);
                offsets.emplace_back(0, byte_offset / CD_SAMPLE_SIZE - CD_DATA_SIZE_SAMPLES);
                LOG("Atari Jaguar disc detected");
            }
        }
    }

    // VideoNow
    if(offsets.empty() && toc.sessions.size() == 1)
    {
        auto &t = toc.sessions.front().tracks.front();

        int32_t lba_start = sample_to_lba(nonzero_data_range.first, 0);

        static const std::vector<uint8_t> videonow_magic = { 0xE1, 0xE1, 0xE1, 0x01, 0xE1, 0xE1, 0xE1, 0x00 };
        int32_t byte_offset = byte_offset_by_magic(lba_start, t.lba_end, state_fs, scm_fs, videonow_magic);
        if(byte_offset != std::numeric_limits<int32_t>::max())
        {
            offsets.emplace_back(0, byte_offset / CD_SAMPLE_SIZE + CD_DATA_SIZE_SAMPLES * lba_start);
            LOG("VideoNow disc detected");
        }
    }

    // VideoNow Color
    if(offsets.empty() && toc.sessions.size() == 1)
    {
        auto &t = toc.sessions.front().tracks.front();

        int32_t lba_start = sample_to_lba(nonzero_data_range.first, 0);

        static const std::vector<uint8_t> videonow_magic_color = { 0x81, 0xE3, 0xE3, 0xC7, 0xC7, 0x81, 0x81, 0xE3 };
        int32_t byte_offset = byte_offset_by_magic(lba_start, t.lba_end, state_fs, scm_fs, videonow_magic_color);
        if(byte_offset != std::numeric_limits<int32_t>::max())
        {
            offsets.emplace_back(0, byte_offset / CD_SAMPLE_SIZE + CD_DATA_SIZE_SAMPLES * lba_start);
            LOG("VideoNow Color (Color / Jr. / XP / Color FX) disc detected");
        }
    }

    // perfect audio offset
    if(offsets.empty())
    {
        std::vector<std::pair<int32_t, int32_t>> offset_ranges;
        uint16_t silence_level = disc_offset_by_silence(offset_ranges, index0_ranges, silence_ranges);
        if(silence_level < silence_ranges.size())
        {
            std::string offset_string;
            for(uint32_t i = 0; i < offset_ranges.size(); ++i)
            {
                auto const &r = offset_ranges[i];

                if(r.first == r.second)
                    offset_string += std::format("{:+}{}", r.first, i + 1 == offset_ranges.size() ? "" : ", ");
                else
                    offset_string += std::format("[{:+} .. {:+}]{}", r.first, r.second, i + 1 == offset_ranges.size() ? "" : ", ");
            }
            LOG("Perfect Audio Offset (silence level: {}): {}", silence_level, offset_string);

            // only one perfect offset exists
            if(offset_ranges.size() == 1 && offset_ranges.front().first == offset_ranges.front().second && !silence_level)
            {
                offsets.emplace_back(0, offset_ranges.front().first);
                LOG("Perfect Audio Offset applied");
            }
        }
    }

    // move data
    if(offsets.empty())
    {
        int32_t toc_sample_size = nonzero_toc_range.second - nonzero_toc_range.first;
        int32_t data_sample_size = nonzero_data_range.second - nonzero_data_range.first;

        // attempt to move data only if sample data range fits into TOC calculated range
        if(data_sample_size <= toc_sample_size)
        {
            int32_t write_offset = std::numeric_limits<int32_t>::max();

            // move data out of lead-out
            if(nonzero_data_range.second > nonzero_toc_range.second)
            {
                write_offset = nonzero_data_range.second - nonzero_toc_range.second;
                LOG("moving data out of lead-out (difference: {:+})", write_offset);
            }
            // move data out of lead-in only if we can get rid of it whole
            else if(nonzero_data_range.first < 0 && data_sample_size <= nonzero_toc_range.second)
            {
                write_offset = nonzero_data_range.first;
                LOG("moving data out of lead-in (difference: {:+})", write_offset);
            }
            // move data out of TOC
            else if(nonzero_data_range.first < nonzero_toc_range.first && data_sample_size <= toc_sample_size)
            {
                write_offset = nonzero_data_range.first - nonzero_toc_range.first;
                LOG("moving data out of TOC (difference: {:+})", write_offset);
            }

            if(write_offset != std::numeric_limits<int32_t>::max())
                offsets.emplace_back(0, write_offset);
        }
    }

    // fallback
    if(offsets.empty())
    {
        offsets.emplace_back(0, 0);
        LOG("fallback offset 0 applied");
    }

    auto offset_manager = std::make_shared<const OffsetManager>(offsets);

    // FIXME: rework non-zero area detection
    // a bleem! disc changes the write offset for session 3, so its shift is always corrected
    if(!options.correct_offset_shift && !bleem && !gdrom && offsets.size() > 1)
    {
        LOG("warning: offset shift detected, to apply correction please use an option");

        offsets.clear();
        offsets.emplace_back(0, offset_manager->getOffset(0));
        offset_manager = std::make_shared<const OffsetManager>(offsets);
    }

    // output disc write offset
    {
        int32_t disc_write_offset = 0;
        disc_write_offset = offset_manager->getOffset(0);

        LOG("disc write offset: {:+}", disc_write_offset);
        LOG("");
    }

    if(offsets.size() > 1)
    {
        LOG("offset shift correction applied: ");
        for(auto const &o : offsets)
            LOG("  LBA: {:6}, offset: {:+}", o.first, o.second);
        LOG("");
    }

    // identify CD-I tracks, needed for CUE-sheet generation
    for(auto &s : toc.sessions)
        for(auto &t : s.tracks)
            if(t.control & (uint8_t)ChannelQ::Control::DATA && !t.indices.empty() && t.track_number != bcd_decode(CD_LEADOUT_TRACK_NUMBER))
            {
                uint32_t file_offset = (t.indices.front() - LBA_START) * CD_DATA_SIZE + offset_manager->getOffset(t.indices.front()) * CD_SAMPLE_SIZE;
                auto form1_reader = std::make_unique<Image_SCRAM_Reader>(scm_fs, file_offset, t.lba_end - t.indices.front());

                iso9660::PrimaryVolumeDescriptor pvd;
                if(iso9660::Browser::findDescriptor((iso9660::VolumeDescriptor &)pvd, form1_reader.get(), iso9660::VolumeDescriptorType::PRIMARY)
                    && to_string_view(pvd.standard_identifier) == iso9660::DESCRIPTOR_ID_CDI)
                    t.cdi = true;
            }

    // check if pre-gap is complete
    for(uint32_t i = 0; i < toc.sessions.size(); ++i)
    {
        auto &t = toc.sessions[i].tracks.front();

        int32_t pregap_end = i ? t.indices.front() : 0;
        int32_t pregap_start = pregap_end - CD_PREGAP_SIZE;

        uint32_t unavailable = 0;
        for(int32_t lba = pregap_start; lba != pregap_end; ++lba)
        {
            std::vector<State> state(CD_DATA_SIZE_SAMPLES);
            read_entry(state_fs, (uint8_t *)state.data(), CD_DATA_SIZE_SAMPLES, lba - LBA_START, 1, -offset_manager->getOffset(lba), (uint8_t)State::ERROR_SKIP);

            for(auto const &s : state)
                if(s == State::ERROR_SKIP)
                {
                    ++unavailable;
                    break;
                }
        }

        if(unavailable)
            LOG("warning: incomplete pre-gap (session: {}, unavailable: {}/{})", toc.sessions[i].session_number, unavailable, pregap_end - pregap_start);
    }

    // check session pre-gap for non-zero data
    for(uint32_t i = 0; i < toc.sessions.size(); ++i)
    {
        auto &s = toc.sessions[i];
        auto &t = s.tracks.front();

        int32_t leadin_start = i ? toc.sessions[i - 1].tracks.back().lba_end : sample_to_lba(nonzero_data_range.first, offset_manager->getOffset(sample_to_lba(nonzero_data_range.first, 0)));
        int32_t leadin_end = i ? t.indices.front() : 0;
        // the bleem! loader reads the session 2 pre-gap, so it stays in the track
        if(bleem && i == 1)
            leadin_end = t.lba_start;

        // do this before new track insertion
        t.lba_start = leadin_end;

        // if it's not empty, construct 00 track with non-zero data
        uint32_t nonzero_count = 0;
        if(leadin_end > leadin_start)
            nonzero_count = find_non_zero_range(scm_fs, state_fs, leadin_start, leadin_end, offset_manager, t.control & (uint8_t)ChannelQ::Control::DATA, false);
        if(nonzero_count)
        {
            auto t_00 = t;

            t_00.track_number = 0;
            t_00.lba_start = leadin_end - nonzero_count;
            t_00.lba_end = leadin_end;
            t_00.indices.clear();

            s.tracks.insert(s.tracks.begin(), t_00);

            LOG("warning: lead-in contains non-zero data (session: {}, sectors: {}/{})", s.session_number, nonzero_count, leadin_end - leadin_start);
        }
    }

    // check session lead-out for non-zero data
    for(auto &s : toc.sessions)
    {
        auto &t = s.tracks.back();

        auto nonzero_count = find_non_zero_range(scm_fs, state_fs, t.lba_start, t.lba_end, offset_manager, t.control & (uint8_t)ChannelQ::Control::DATA, true);
        if(nonzero_count)
            LOG("warning: lead-out contains non-zero data (session: {}, sectors: {}/{})", s.session_number, nonzero_count, t.lba_end - t.lba_start);

        t.lba_end = t.lba_start + nonzero_count;
    }

    // check if session lead-in/lead-out is isolated by one good sector
    for(uint32_t i = 0; i < toc.sessions.size(); ++i)
    {
        auto &t_s = toc.sessions[i].tracks.front();
        auto &t_e = toc.sessions[i].tracks.back();

        std::vector<State> state(CD_DATA_SIZE_SAMPLES);

        read_entry(state_fs, (uint8_t *)state.data(), CD_DATA_SIZE_SAMPLES, t_s.lba_start - 1 - LBA_START, 1, -offset_manager->getOffset(t_s.lba_start - 1), (uint8_t)State::ERROR_SKIP);
        for(auto const &s : state)
            if(s == State::ERROR_SKIP)
            {
                LOG("warning: lead-in starts with unavailable sector (session: {})", toc.sessions[i].session_number);
                break;
            }

        read_entry(state_fs, (uint8_t *)state.data(), CD_DATA_SIZE_SAMPLES, t_e.lba_end - LBA_START, 1, -offset_manager->getOffset(t_e.lba_end), (uint8_t)State::ERROR_SKIP);
        for(auto const &s : state)
            if(s == State::ERROR_SKIP)
            {
                LOG("warning: lead-out ends with unavailable sector (session: {})", toc.sessions[i].session_number);
                break;
            }
    }

    std::vector<Range<int32_t>> protection;
    protection_to_ranges(protection, ctx.protection);
    protection_ranges_from_lba_ranges(protection, string_to_ranges<int32_t>(options.skip), 0);
    if(bleem)
        for(auto const &t : toc.sessions[1].tracks)
            if(!optional_track(t.track_number))
                bleem_protect_track(protection, t, scm_fs, state_fs, offset_manager);

    // determine data track modes
    fill_track_modes(ctx, toc, scm_fs, state_fs, offset_manager, options);

    // check tracks
    LOG("checking tracks");
    if(check_tracks(ctx, toc, scm_fs, state_fs, offset_manager, protection, cdr, gdrom, options) && !options.force_split)
        throw_line("data errors detected, unable to continue");
    LOG("done");
    LOG("");

    // write tracks
    LOG("writing tracks");
    write_tracks(ctx, toc, scm_fs, state_fs, offset_manager, protection, dreamcast, options);
    LOG("done");
    LOG("");

    if(toc.sessions.size() > 1)
    {
        LOG("multisession: ");
        for(auto const &s : toc.sessions)
            LOG("  session {}: {}-{}", s.session_number, s.tracks.front().indices.empty() ? s.tracks.front().lba_start : s.tracks.front().indices.front(), s.tracks.back().lba_end - 1);
        LOG("");
    }

    // write CUE-sheet
    if(toc.cd_text_lang.size() > 1)
    {
        for(uint32_t i = 0; i < toc.cd_text_lang.size(); ++i)
            cue_process(i ? std::format("{}_{:02X}.cue", options.image_name, toc.cd_text_lang[i]) : std::format("{}.cue", options.image_name), toc, i, gdrom, options);
    }
    else
        cue_process(std::format("{}.cue", options.image_name), toc, 0, gdrom, options);
}

}
