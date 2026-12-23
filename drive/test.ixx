module;
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <vector>
#include "throw_line.hh"

export module drive.test;

import cd.cd;
import cd.common;
import cd.dump;
import cd.subcode;
import cd.toc;
import common;
import drive;
import drive.mediatek;
import drive.plextor;
import options;
import scsi.cmd;
import scsi.mmc;
import scsi.sptd;
import utils.animation;
import utils.file_io;
import utils.logger;



namespace gpsxre
{

const std::map<READ_CD_ErrorField, std::string> ERROR_FIELD_STRING = {
    { READ_CD_ErrorField::NONE,   "NONE"  },
    { READ_CD_ErrorField::C2,     "C2"    },
    { READ_CD_ErrorField::C2_BEB, "C2BEB" }
};

const std::map<READ_CD_SubChannel, std::string> SUB_CHANNEL_STRING = {
    { READ_CD_SubChannel::NONE, "NONE"  },
    { READ_CD_SubChannel::RAW,  "SUB"   },
    { READ_CD_SubChannel::Q,    "SUBQ"  },
    { READ_CD_SubChannel::RW,   "SUBRW" },
};

const std::map<READ_CDDA_SubCode, std::string> SUB_CODE_STRING = {
    { READ_CDDA_SubCode::DATA,        "DATA"        },
    { READ_CDDA_SubCode::DATA_SUBQ,   "DATA_SUBQ"   },
    { READ_CDDA_SubCode::DATA_SUB,    "DATA_SUB"    },
    { READ_CDDA_SubCode::DATA_C2_SUB, "DATA_C2_SUB" }
};


const uint32_t READ_OFFSET_SECTORS = 4;
const uint32_t READ_OFFSET_SECTORS_LIMIT = 1000;
const uint32_t C2_SHIFT_SECTORS = 3;
const uint32_t C2_SHIFT_SECTORS_LIMIT = 100;
const uint32_t C2_SHIFT_SCSI_ERRORS_LIMIT = 10;
const uint32_t C2_SHIFT_MISMATCH_LIMIT = 100;


// detects the drive read offset by finding a sector the drive returns scrambled in an error free dump
std::optional<int32_t> drive_test_read_offset(Context &ctx, const Options &options, std::fstream &fs_scram, int32_t lba_start, int32_t lba_end)
{
    std::optional<int32_t> read_offset;

    auto layout = sector_order_layout(ctx.drive_config.sector_order);

    std::vector<uint8_t> sector_buffer(CD_RAW_DATA_SIZE);
    std::vector<uint8_t> data_reference(CD_DATA_SIZE * (2 * READ_OFFSET_SECTORS + 1));

    lba_end = std::min(lba_end, lba_start + (int32_t)READ_OFFSET_SECTORS_LIMIT);
    for(int32_t lba = lba_start; lba < lba_end && !read_offset; ++lba)
    {
        LOGC_RF("{} LBA: {:6}/{}, read offset", spinner_animation(), lba, lba_end);

        bool unscrambled = options.force_unscrambled;
        auto status = read_sectors(*ctx.sptd, sector_buffer, unscrambled, ctx.drive_config, lba, 1, false);
        if(status.status_code || unscrambled)
            continue;

        read_entry(fs_scram, data_reference.data(), CD_DATA_SIZE, lba - LBA_START - READ_OFFSET_SECTORS, 2 * READ_OFFSET_SECTORS + 1, 0, 0);

        // a sector found once on a sample boundary is error free and not silence
        std::span<const uint8_t> data(sector_buffer.data() + layout.data_offset, CD_DATA_SIZE);
        auto it = std::search(data_reference.begin(), data_reference.end(), data.begin(), data.end());
        if(it != data_reference.end() && std::search(it + 1, data_reference.end(), data.begin(), data.end()) == data_reference.end())
        {
            int32_t offset = (int32_t)(READ_OFFSET_SECTORS * CD_DATA_SIZE) - (int32_t)(it - data_reference.begin());
            if(offset % CD_SAMPLE_SIZE == 0)
                read_offset = offset / CD_SAMPLE_SIZE;
        }
    }

    if(read_offset)
        LOG_R("read offset: {:+}", *read_offset);
    else
        LOG_R("read offset: no scrambled sector found in reference dump");

    return read_offset;
}


// detects the drive C2 shift by lining up the samples that differ from an error free dump with the C2 bits the drive reports
void drive_test_c2_shift(Context &ctx, const Options &options, const TOC &toc, std::fstream &fs_scram, std::fstream &fs_state, int32_t lba_start, int32_t lba_end, int32_t read_offset)
{
    auto layout = sector_order_layout(ctx.drive_config.sector_order);
    if(layout.c2_offset == CD_RAW_DATA_SIZE)
    {
        LOG("C2 shift: sector order has no C2");
        return;
    }

    // sectors the drive returns unscrambled are aligned to the disc write offset
    int32_t data_drive_offset = read_offset;
    if(options.dump_write_offset)
        data_drive_offset = -*options.dump_write_offset;
    else if(auto disc_offset = find_disc_offset(toc, fs_state, fs_scram))
        data_drive_offset = -*disc_offset;

    std::vector<uint8_t> sector_buffer(CD_RAW_DATA_SIZE * C2_SHIFT_SECTORS);
    std::vector<uint8_t> c2(CD_C2_SIZE * C2_SHIFT_SECTORS);
    std::vector<uint8_t> data_reference(CD_DATA_SIZE);
    std::vector<State> state_reference(CD_DATA_SIZE_SAMPLES);
    std::vector<uint8_t> mismatch(CD_DATA_SIZE_SAMPLES);
    std::vector<uint32_t> hits(CD_C2_SIZE * (C2_SHIFT_SECTORS - 1) + 1);

    uint32_t mismatches = 0;
    uint32_t sectors = 0;
    uint32_t scsi_errors = 0;
    uint32_t clean_match = 0;
    uint32_t clean_mismatch = 0;

    // one pass without retries, stops early to stay gentle on the drive
    for(int32_t lba = lba_start; lba < lba_end && sectors < C2_SHIFT_SECTORS_LIMIT && scsi_errors < C2_SHIFT_SCSI_ERRORS_LIMIT; ++lba)
    {
        LOGC_RF("{} [{:3}%] LBA: {:6}/{}, C2 sectors: {}/{}", spinner_animation(), 100 * (lba - lba_start) / (lba_end - lba_start), lba, lba_end, sectors, C2_SHIFT_SECTORS_LIMIT);

        // the C2 of a sector is looked for in the same read command, as read_sector does
        bool unscrambled = options.force_unscrambled;
        auto status = read_sectors(*ctx.sptd, sector_buffer, unscrambled, ctx.drive_config, lba, C2_SHIFT_SECTORS, false);
        if(status.status_code)
        {
            ++scsi_errors;

            if(options.verbose)
                LOGC_R("[LBA: {:6}] SCSI error ({})", lba, SPTD::StatusMessage(status));

            continue;
        }
        scsi_errors = 0;

        for(uint32_t i = 0; i < C2_SHIFT_SECTORS; ++i)
            std::copy_n(sector_buffer.data() + layout.size * i + layout.c2_offset, CD_C2_SIZE, c2.data() + CD_C2_SIZE * i);

        int32_t offset = unscrambled ? data_drive_offset : read_offset;
        read_entry(fs_scram, data_reference.data(), CD_DATA_SIZE, lba - LBA_START, 1, offset * CD_SAMPLE_SIZE, 0);
        read_entry(fs_state, (uint8_t *)state_reference.data(), CD_DATA_SIZE_SAMPLES, lba - LBA_START, 1, offset, (uint8_t)State::ERROR_SKIP);

        uint32_t count = 0;
        for(uint32_t i = 0; i < CD_DATA_SIZE_SAMPLES; ++i)
        {
            mismatch[i] =
                state_reference[i] == State::SUCCESS && memcmp(sector_buffer.data() + layout.data_offset + i * CD_SAMPLE_SIZE, data_reference.data() + i * CD_SAMPLE_SIZE, CD_SAMPLE_SIZE) != 0;
            count += mismatch[i];
        }

        if(c2_bits_count(c2))
        {
            if(count)
            {
                c2_shift_count(hits, mismatch, c2);
                mismatches += count;
                ++sectors;
            }
        }
        else if(count)
        {
            ++clean_mismatch;

            if(clean_mismatch >= C2_SHIFT_MISMATCH_LIMIT && clean_mismatch > clean_match)
                throw_line("disc data doesn't match reference dump");
        }
        else
            ++clean_match;
    }

    if(mismatches)
    {
        auto best = std::max_element(hits.begin(), hits.end());
        LOG_R("C2 shift: {} (mismatching samples flagged: {}/{}, sectors: {})", best - hits.begin(), *best, mismatches, sectors);
        if(*best * 2 < mismatches)
            LOG("warning: most mismatching samples are not flagged by C2");
    }
    else
        LOG_R("C2 shift: no C2 errors found");
}


// detects drive properties by comparing the disc with its error free dump
void drive_test_reference(Context &ctx, const Options &options, const TOC &toc)
{
    std::fstream fs_scram(options.drive_test_reference + ".scram", std::fstream::in | std::fstream::binary);
    std::fstream fs_state(options.drive_test_reference + ".state", std::fstream::in | std::fstream::binary);
    if(!fs_scram.is_open() || !fs_state.is_open())
        throw_line("unable to open reference dump files ({})", options.drive_test_reference);

    int32_t lba_start = options.lba_start ? *options.lba_start : toc.sessions.front().tracks.front().lba_start;
    int32_t lba_end = options.lba_end ? *options.lba_end : toc.sessions.back().tracks.back().lba_start;

    // the detected read offset aligns the disc to the reference, the configured one is the fallback
    auto read_offset = drive_test_read_offset(ctx, options, fs_scram, lba_start, lba_end);

    drive_test_c2_shift(ctx, options, toc, fs_scram, fs_state, lba_start, lba_end, read_offset ? *read_offset : ctx.drive_config.read_offset);
}


export int redumper_drive_test(Context &ctx, Options &options)
{
    int exit_code = 0;

    SPTD::Status status;

    std::vector<uint8_t> toc_buffer;
    status = cmd_read_toc(*ctx.sptd, toc_buffer, false, READ_TOC_Format::TOC, 1);
    if(status.status_code)
        throw_line("failed to read TOC, SCSI ({})", SPTD::StatusMessage(status));
    TOC toc(toc_buffer, false);

    if(!options.drive_test_reference.empty())
    {
        drive_test_reference(ctx, options, toc);
        return exit_code;
    }

    std::optional<int32_t> data_lba, audio_lba;
    for(auto const &s : toc.sessions)
        for(auto const &t : s.tracks)
        {
            // data
            if(t.control & (uint8_t)ChannelQ::Control::DATA)
            {
                if(!data_lba)
                    data_lba = t.lba_start;
            }
            // audio
            else
            {
                if(!audio_lba)
                    audio_lba = t.lba_start;
            }

            if(data_lba && audio_lba)
                break;
        }

    if(!data_lba)
        throw_line("no data tracks detected, please use known error free mixed mode disc");
    if(!audio_lba)
        throw_line("no audio tracks detected, please use known error free mixed mode disc");

    std::vector<std::tuple<std::string, int32_t, READ_CD_ExpectedSectorType>> be_tests{
        { "audio",     *audio_lba, READ_CD_ExpectedSectorType::CD_DA     },
        { "data",      *data_lba,  READ_CD_ExpectedSectorType::ALL_TYPES },
        { "scrambled", *data_lba,  READ_CD_ExpectedSectorType::CD_DA     }
    };

    for(auto t : be_tests)
    {
        std::set<std::string> sector_orders;
        for(auto ef : ERROR_FIELD_STRING)
        {
            for(auto sc : SUB_CHANNEL_STRING)
            {
                std::vector<uint8_t> sector_buffer(CD_DATA_SIZE + CD_C2BEB_SIZE + CD_SUBCODE_SIZE);
                status = cmd_read_cd(*ctx.sptd, sector_buffer.data(), sector_buffer.size(), std::get<1>(t), 1, std::get<2>(t), ef.first, sc.first);
                if(status.status_code)
                {
                    if(options.verbose)
                        LOGC("[LBA: {:6}] SCSI error ({})", std::get<1>(t), SPTD::StatusMessage(status));
                }
                else
                {
                    // RAW/Q can't be zeroed
                    std::span<const uint8_t> sector_c2_sub(&sector_buffer[CD_DATA_SIZE], CD_C2BEB_SIZE + CD_SUBCODE_SIZE);
                    if(sc.first == READ_CD_SubChannel::RAW || sc.first == READ_CD_SubChannel::Q)
                    {
                        if(std::all_of(sector_c2_sub.begin(), sector_c2_sub.end(), [](uint8_t value) { return value == 0; }))
                        {
                            if(options.verbose)
                                LOGC("warning: subcode is zeroed, skipping (sector type: {}, error field: {}, sub channel: {})", std::get<0>(t), ef.second, sc.second);
                            continue;
                        }
                    }

                    std::string message1, message2;
                    if(ef.first != READ_CD_ErrorField::NONE)
                        message1 = std::format("_{}", ef.second);
                    if(sc.first != READ_CD_SubChannel::NONE)
                        message2 = std::format("_{}", sc.second);

                    // detect C2/SUB order
                    if(ef.first != READ_CD_ErrorField::NONE && sc.first != READ_CD_SubChannel::NONE)
                    {
                        std::span<const uint8_t> sector_c2(&sector_buffer[CD_DATA_SIZE], ef.first == READ_CD_ErrorField::C2 ? CD_C2_SIZE : CD_C2BEB_SIZE);

                        if(std::any_of(sector_c2.begin(), sector_c2.end(), [](uint8_t value) { return value != 0; }))
                            message1.swap(message2);
                    }

                    sector_orders.emplace(std::format("DATA{}{}", message1, message2));
                }
            }
        }

        LOG("READ CD (BE) command ({}): {}", std::get<0>(t), sector_orders.empty() ? "no" : "yes");
        for(auto so : sector_orders)
            LOG("  {}", so);
        LOG("");
    }

    for(auto t : be_tests)
    {
        std::set<std::string> sector_orders;
        for(auto ef : ERROR_FIELD_STRING)
        {
            for(auto sc : SUB_CHANNEL_STRING)
            {
                std::vector<uint8_t> sector_buffer(CD_DATA_SIZE + CD_C2BEB_SIZE + CD_SUBCODE_SIZE);
                status = cmd_read_cd_msf(*ctx.sptd, sector_buffer.data(), sector_buffer.size(), LBA_to_MSF(std::get<1>(t)), LBA_to_MSF(std::get<1>(t) + 1), std::get<2>(t), ef.first, sc.first);
                if(status.status_code)
                {
                    if(options.verbose)
                        LOGC("[LBA: {:6}] SCSI error ({})", std::get<1>(t), SPTD::StatusMessage(status));
                }
                else
                {
                    // RAW/Q can't be zeroed
                    std::span<const uint8_t> sector_c2_sub(&sector_buffer[CD_DATA_SIZE], CD_C2BEB_SIZE + CD_SUBCODE_SIZE);
                    if(sc.first == READ_CD_SubChannel::RAW || sc.first == READ_CD_SubChannel::Q)
                    {
                        if(std::all_of(sector_c2_sub.begin(), sector_c2_sub.end(), [](uint8_t value) { return value == 0; }))
                        {
                            if(options.verbose)
                                LOGC("warning: subcode is zeroed, skipping (sector type: {}, error field: {}, sub channel: {})", std::get<0>(t), ef.second, sc.second);
                            continue;
                        }
                    }

                    std::string message1, message2;
                    if(ef.first != READ_CD_ErrorField::NONE)
                        message1 = std::format("_{}", ef.second);
                    if(sc.first != READ_CD_SubChannel::NONE)
                        message2 = std::format("_{}", sc.second);

                    // detect C2/SUB order
                    if(ef.first != READ_CD_ErrorField::NONE && sc.first != READ_CD_SubChannel::NONE)
                    {
                        std::span<const uint8_t> sector_c2(&sector_buffer[CD_DATA_SIZE], ef.first == READ_CD_ErrorField::C2 ? CD_C2_SIZE : CD_C2BEB_SIZE);

                        if(std::any_of(sector_c2.begin(), sector_c2.end(), [](uint8_t value) { return value != 0; }))
                            message1.swap(message2);
                    }

                    sector_orders.emplace(std::format("DATA{}{}", message1, message2));
                }
            }
        }

        LOG("READ CD MSF (B9) command ({}): {}", std::get<0>(t), sector_orders.empty() ? "no" : "yes");
        for(auto so : sector_orders)
            LOG("  {}", so);
        LOG("");
    }

    for(auto t : be_tests)
    {
        std::set<std::string> sector_orders;
        for(auto ef : ERROR_FIELD_STRING)
        {
            for(auto sc : SUB_CHANNEL_STRING)
            {
                std::vector<uint8_t> sector_buffer(CD_DATA_SIZE + CD_C2BEB_SIZE + CD_SUBCODE_SIZE);
                status = cmd_read_cd_msf_d5(*ctx.sptd, sector_buffer.data(), sector_buffer.size(), LBA_to_MSF(std::get<1>(t)), LBA_to_MSF(std::get<1>(t) + 1), std::get<2>(t), ef.first, sc.first);
                if(status.status_code)
                {
                    if(options.verbose)
                        LOGC("[LBA: {:6}] SCSI error ({})", std::get<1>(t), SPTD::StatusMessage(status));
                }
                else
                {
                    // RAW/Q can't be zeroed
                    std::span<const uint8_t> sector_c2_sub(&sector_buffer[CD_DATA_SIZE], CD_C2BEB_SIZE + CD_SUBCODE_SIZE);
                    if(sc.first == READ_CD_SubChannel::RAW || sc.first == READ_CD_SubChannel::Q)
                    {
                        if(std::all_of(sector_c2_sub.begin(), sector_c2_sub.end(), [](uint8_t value) { return value == 0; }))
                        {
                            if(options.verbose)
                                LOGC("warning: subcode is zeroed, skipping (sector type: {}, error field: {}, sub channel: {})", std::get<0>(t), ef.second, sc.second);
                            continue;
                        }
                    }

                    std::string message1, message2;
                    if(ef.first != READ_CD_ErrorField::NONE)
                        message1 = std::format("_{}", ef.second);
                    if(sc.first != READ_CD_SubChannel::NONE)
                        message2 = std::format("_{}", sc.second);

                    // detect C2/SUB order
                    if(ef.first != READ_CD_ErrorField::NONE && sc.first != READ_CD_SubChannel::NONE)
                    {
                        std::span<const uint8_t> sector_c2(&sector_buffer[CD_DATA_SIZE], ef.first == READ_CD_ErrorField::C2 ? CD_C2_SIZE : CD_C2BEB_SIZE);

                        if(std::any_of(sector_c2.begin(), sector_c2.end(), [](uint8_t value) { return value != 0; }))
                            message1.swap(message2);
                    }

                    sector_orders.emplace(std::format("DATA{}{}", message1, message2));
                }
            }
        }

        LOG("READ CD MSF (D5) command ({}): {}", std::get<0>(t), sector_orders.empty() ? "no" : "yes");
        for(auto so : sector_orders)
            LOG("  {}", so);
        LOG("");
    }

    std::vector<std::tuple<std::string, int32_t>> d8_tests{
        { "audio", *audio_lba },
        { "data",  *data_lba  }
    };

    bool d8 = false;
    for(auto t : d8_tests)
    {
        std::set<std::string> sector_orders;
        for(auto sc : SUB_CODE_STRING)
        {
            std::vector<uint8_t> sector_buffer(CD_DATA_SIZE + CD_C2_SIZE + CD_SUBCODE_SIZE);
            status = cmd_read_cdda(*ctx.sptd, sector_buffer.data(), sector_buffer.size(), std::get<1>(t), 1, sc.first);
            if(status.status_code)
            {
                if(options.verbose)
                    LOGC("[LBA: {:6}] SCSI error ({})", std::get<1>(t), SPTD::StatusMessage(status));
            }
            else
            {
                sector_orders.emplace(sc.second);

                if(sc.first == READ_CDDA_SubCode::DATA_SUB)
                    d8 = true;
            }
        }

        LOG("READ CDDA (D8) command ({}): {}", std::get<0>(t), sector_orders.empty() ? "no" : "yes");
        for(auto so : sector_orders)
            LOG("  {}", so);
        LOG("");
    }

    bool plextor_leadin = false;
    if(!options.drive_test_skip_plextor_leadin && d8)
    {
        LOG("PLEXTOR: attempting to read lead-in");
        auto leadin = plextor_leadin_read(*ctx.sptd, 0);
        auto errors_count = std::count_if(leadin.begin(), leadin.end(), [](const std::pair<SPTD::Status, std::vector<uint8_t>> &value) { return value.first.status_code != 0; });

        plextor_leadin = errors_count < leadin.size();

        LOG("");
    }
    LOG("PLEXTOR lead-in: {}", options.drive_test_skip_plextor_leadin ? "skipped" : (plextor_leadin ? "yes" : "no"));
    uint32_t pregap_count = 0;
    for(int32_t lba = plextor_leadin ? -75 : -135; lba < 0; ++lba)
    {
        std::vector<uint8_t> sector_buffer(CD_DATA_SIZE + CD_C2BEB_SIZE + CD_SUBCODE_SIZE);
        status = cmd_read_cd(*ctx.sptd, sector_buffer.data(), sector_buffer.size(), lba, 1, READ_CD_ExpectedSectorType::ALL_TYPES, READ_CD_ErrorField::NONE, READ_CD_SubChannel::NONE);
        if(status.status_code)
        {
            if(options.verbose)
                LOGC("[LBA: {:6}] SCSI error ({})", lba, SPTD::StatusMessage(status));
        }
        else
        {
            ++pregap_count;
        }
    }
    LOG("lead-in/pre-gap: {}", pregap_count ? std::format("{} sectors", pregap_count) : "no");

    uint32_t leadout_count = 0;
    for(uint32_t i = 0; i < OVERREAD_COUNT + 10; ++i)
    {
        int32_t lba = toc.sessions.back().tracks.back().lba_start + i;

        std::vector<uint8_t> sector_buffer(CD_DATA_SIZE + CD_C2BEB_SIZE + CD_SUBCODE_SIZE);
        status = cmd_read_cd(*ctx.sptd, sector_buffer.data(), sector_buffer.size(), lba, 1, READ_CD_ExpectedSectorType::CD_DA, READ_CD_ErrorField::NONE, READ_CD_SubChannel::NONE);
        if(status.status_code)
            status = cmd_read_cd(*ctx.sptd, sector_buffer.data(), sector_buffer.size(), lba, 1, READ_CD_ExpectedSectorType::ALL_TYPES, READ_CD_ErrorField::NONE, READ_CD_SubChannel::NONE);

        if(status.status_code)
        {
            if(options.verbose)
                LOGC("[LBA: {:6}] SCSI error ({})", lba, SPTD::StatusMessage(status));
            break;
        }
        else
        {
            ++leadout_count;
        }
    }
    bool leadout_more = leadout_count > OVERREAD_COUNT;
    if(leadout_more)
        leadout_count = OVERREAD_COUNT;
    LOG("lead-out: {}", leadout_count ? std::format("{}{} sectors", leadout_count, leadout_more ? "+" : "") : "no");

    bool mt_cache_read = false;
    if(!options.drive_test_skip_cache_read)
    {
        std::vector<uint8_t> cache;
        status = mediatek_cache_read(*ctx.sptd, cache, 32 * CHUNK_1MB);
        if(status.status_code)
        {
            if(options.verbose)
                LOGC("read cache failed, SCSI ({})", SPTD::StatusMessage(status));
        }
        else
        {
            uint32_t cache_size = mediatek_find_cache_size(cache, 256 * 1024, 95);

            LOG("MEDIATEK memory space: {}Mb", cache_size / 1024 / 1024);

            mt_cache_read = true;
        }
    }
    LOG("MEDIATEK cache read (F1): {}", options.drive_test_skip_cache_read ? "skipped" : (mt_cache_read ? "yes" : "no"));

    return exit_code;
}

}
