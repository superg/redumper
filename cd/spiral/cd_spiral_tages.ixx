module;
#include <algorithm>
#include <array>
#include <bitset>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include "throw_line.hh"

export module cd.spiral.tages;

import cd.cd;
import cd.cdrom;
import cd.common;
import cd.scrambler;
import cd.spiral;
import cd.spiral_refine;
import cd.subcode;
import common;
import drive;
import options;
import scsi.cmd;
import scsi.mmc;
import scsi.sptd;
import utils.animation;
import utils.file_io;
import utils.logger;
import utils.misc;
import utils.signal;



namespace gpsxre
{

constexpr uint8_t TAGES_MARKER[] = { 0, 0, 2, 0 };
// a missed jump follows the main spiral indefinitely
constexpr int32_t MAX_TAGES_FRAMES = 640;


bool tages_sector(std::span<const uint8_t> data, Sector &sector)
{
    if(data.size() < CD_DATA_SIZE || std::memcmp(data.data(), CD_DATA_SYNC, sizeof(CD_DATA_SYNC)))
        return false;
    Scrambler::process((uint8_t *)&sector, data.data(), 0, CD_DATA_SIZE);
    return sector.header.mode == 1 && BCDMSF_valid(sector.header.address);
}


struct TagesArea
{
    std::vector<int32_t> markers;

    // keep the strongest group that fits in the observed 265-sector area
    void consider(std::vector<int32_t> &group)
    {
        if(group.size() >= 3 && group.size() > markers.size() && group.back() - group.front() < 265)
            markers.swap(group);
        group.clear();
    }


    // both dense and sparse marker groups are centered about 145 sectors into the parallel area
    int32_t start() const
    {
        return (markers.front() + markers.back()) / 2 - 145;
    }
};


TagesArea find_tages(const std::string &prefix)
{
    std::fstream main_file(prefix + ".main.raw", std::ios::in | std::ios::binary);
    std::fstream sub_file(prefix + ".sub.raw", std::ios::in | std::ios::binary);
    if(!main_file.is_open() || !sub_file.is_open())
        throw_line("unable to open capture files (capture: {})", prefix);

    constexpr int32_t BATCH = 256;
    int32_t frames = (int32_t)scale_up(std::filesystem::file_size(prefix + ".sub.raw"), CD_SUBCODE_SIZE);
    std::vector<uint8_t> buffer((BATCH + 1) * CD_DATA_SIZE);
    auto segments = std::get<1>(analyze_spiral_subcode(sub_file, CD_SUBCODE_SIZE, frames, buffer));

    // the main channel sync can straddle the frame boundary even after drive offset compensation
    uint8_t marker[sizeof(TAGES_MARKER)];
    Scrambler::process(marker, TAGES_MARKER, offsetof(Sector, mode1.user_data), sizeof(marker));
    TagesArea best;
    for(size_t segment = 0; segment < segments.size(); ++segment)
    {
        auto [start, lba] = segments[segment];
        int32_t end = segment + 1 < segments.size() ? segments[segment + 1].first : frames;
        std::vector<int32_t> markers;
        std::set<std::array<uint8_t, 64>> samples;
        for(int32_t index = start; index < end; index += BATCH)
        {
            int32_t count = std::min(BATCH, end - index);
            read_entry(main_file, buffer.data(), CD_DATA_SIZE, index, count + 1, 0, 0);
            std::span<const uint8_t> data(buffer.data(), (count + 1) * CD_DATA_SIZE);
            size_t pos = 0;
            while(pos < count * CD_DATA_SIZE)
            {
                auto sync = std::search(data.begin() + pos, data.end(), std::begin(CD_DATA_SYNC), std::end(CD_DATA_SYNC));
                pos = sync - data.begin();
                if(pos >= count * CD_DATA_SIZE)
                    break;
                auto bytes = data.subspan(pos, CD_DATA_SIZE);
                int32_t q_lba = lba + (index - start) + (int32_t)((pos + CD_DATA_SIZE / 2) / CD_DATA_SIZE);
                pos += sizeof(CD_DATA_SYNC);
                if(std::memcmp(bytes.data() + offsetof(Sector, mode1.user_data), marker, sizeof(marker)))
                    continue;
                Sector sector;
                if(!tages_sector(bytes, sector) || BCDMSF_to_LBA(sector.header.address) != q_lba)
                    continue;

                // the bytes after the marker vary widely even on the sparsely marked layout
                std::array<uint8_t, 64> sample;
                std::copy_n(sector.mode1.user_data + sizeof(marker), sample.size(), sample.begin());
                std::bitset<256> values;
                for(auto byte : sample)
                    values.set(byte);
                if(values.count() < sample.size() / 2)
                    continue;

                // the sparse layout has a marker every third sector, allow one missing marker
                if(!markers.empty() && q_lba - markers.back() > 6)
                {
                    best.consider(markers);
                    samples.clear();
                }
                if((markers.empty() || q_lba > markers.back()) && samples.insert(sample).second)
                    markers.push_back(q_lba);
            }
        }
        best.consider(markers);
    }
    return best;
}


std::optional<int32_t> tages_position(const ChannelQ &q)
{
    if(q.isValid() && q.adr == 1 && q.mode1.tno && q.mode1.tno != CD_LEADOUT_TRACK_NUMBER && BCDMSF_valid(q.mode1.a_msf))
        return BCDMSF_to_LBA(q.mode1.a_msf);
    return std::nullopt;
}


void position_tages(SPTD &sptd, int32_t lba)
{
    uint8_t data[FORM1_DATA_SIZE];
    auto status = cmd_read(sptd, data, sizeof(data), lba, 1, false);
    // the first stock read after C4 can complete without transferring data
    if(status.status_code == SPTD::HOST_SHORT_TRANSFER)
        status = cmd_read(sptd, data, sizeof(data), lba, 1, false);
    if(status.status_code)
        throw_line("positioning read failed (LBA: {}, SCSI: {})", lba, SPTD::StatusMessage(status));
}


bool enter_tages(SPTD &sptd, std::span<uint8_t> buffer, int32_t start, SignalINT &signal, bool late)
{
    // measured jump window relative to the estimated start of the parallel area
    constexpr int32_t JUMP_WINDOW_START = -53;
    constexpr int32_t JUMP_WINDOW_END = -27;
    // if the first jump stays on A, end the final approach batch at the later jump point
    constexpr int32_t LATE_JUMP = -22;
    int32_t target = start + (late ? LATE_JUMP : JUMP_WINDOW_START);
    int32_t end = start + (late ? LATE_JUMP + 1 : JUMP_WINDOW_END);
    // only the last frame of a batch can trigger the jump
    buffer = buffer.first(std::min<size_t>(buffer.size(), (JUMP_WINDOW_END - JUMP_WINDOW_START) * CD_RAW_DATA_SIZE));
    position_tages(sptd, std::max(0, start - 3023));
    position_tages(sptd, std::max(0, start - 323));
    std::optional<int32_t> previous;
    for(int32_t read = 0; read < 512 && !signal.interrupt();)
    {
        uint32_t count;
        auto request = buffer;
        if(late && previous && *previous < target)
            request = buffer.first(std::min(buffer.size(), (size_t)(target - *previous) * CD_RAW_DATA_SIZE));
        auto status = read_spiral_batch(sptd, request, CD_RAW_DATA_SIZE, false, count);
        if(status.status_code)
            throw_line("approach read failed (SCSI: {})", SPTD::StatusMessage(status));
        for(uint32_t i = 0; i < count; ++i)
        {
            auto lba = tages_position(subcode_extract_q(buffer.data() + (i + 1) * CD_RAW_DATA_SIZE - CD_SUBCODE_SIZE));
            if(lba && previous && *lba == *previous + 1 && i + 1 == count)
            {
                LOGC_RF("{} approaching TAGES area, LBA: {}", spinner_animation(), *lba);
                if(*lba >= end)
                    return false;
                if(*lba >= target)
                {
                    LOG_R("switching to spiral B (LBA: {})", *lba);
                    if(auto jump = cmd_spiraldrive(sptd, nullptr, 0, SpiralDrive_Operation::SEEK, 0, -1); jump.status_code)
                        throw_line("track jump failed (SCSI: {})", SPTD::StatusMessage(jump));
                    return true;
                }
            }
            previous = lba;
        }
        read += (int32_t)count;
    }
    return false;
}


struct TagesCapture
{
    int32_t count = 0;
    std::vector<uint8_t> data;
    std::vector<uint8_t> c2;
    std::vector<uint8_t> sub;
};


struct TagesRun
{
    int32_t start;
    std::vector<Sector> sectors;
};


// Q can disappear at the transition and the same address can occur on both spirals
std::vector<TagesRun> tages_runs(std::span<const uint8_t> data, std::span<const uint8_t> c2, uint32_t c2_shift)
{
    std::vector<TagesRun> runs;
    size_t pos = 0;
    size_t next = 0;
    uint8_t errors[CD_C2_SIZE] = { 0 };
    while(pos + CD_DATA_SIZE <= data.size())
    {
        auto sync = std::search(data.begin() + pos, data.end(), std::begin(CD_DATA_SYNC), std::end(CD_DATA_SYNC));
        pos = sync - data.begin();
        size_t bit = pos + (size_t)c2_shift * CHAR_BIT;
        if(pos + CD_DATA_SIZE > data.size() || bit + CD_DATA_SIZE > c2.size() * CHAR_BIT)
            break;

        Sector sector;
        if(pos % CD_SAMPLE_SIZE || !tages_sector(data.subspan(pos), sector))
        {
            pos += sizeof(CD_DATA_SYNC);
            continue;
        }
        bit_copy(errors, 0, c2.data(), bit, CD_DATA_SIZE);
        if(c2_bits_count(errors))
        {
            pos += sizeof(CD_DATA_SYNC);
            continue;
        }
        int32_t lba = BCDMSF_to_LBA(sector.header.address);
        if(runs.empty() || pos != next || lba != runs.back().start + (int32_t)runs.back().sectors.size())
            runs.emplace_back().start = lba;
        runs.back().sectors.push_back(sector);
        pos += CD_DATA_SIZE;
        next = pos;
    }
    return runs;
}


// raw main and C2 share the drive read offset, so only the C2 shift remains
bool confirm_tages(const TagesCapture &capture, const TagesArea &area, uint32_t c2_shift)
{
    for(const auto &run : tages_runs(capture.data, capture.c2, c2_shift))
    {
        int32_t end = run.start + (int32_t)run.sectors.size();
        if(run.start > area.markers.front() || end <= area.markers.back())
            continue;
        if(std::none_of(area.markers.begin(), area.markers.end(), [&](int32_t lba) { return !std::memcmp(run.sectors[lba - run.start].mode1.user_data, TAGES_MARKER, sizeof(TAGES_MARKER)); }))
            return true;
    }
    return false;
}


bool capture_tages(SPTD &sptd, std::span<uint8_t> buffer, SignalINT &signal, TagesCapture &capture)
{
    bool no_rearm = true;
    bool lost = false;
    int32_t stalled = 0;
    while(capture.count < MAX_TAGES_FRAMES && !lost && !signal.interrupt())
    {
        uint32_t count;
        auto status = read_spiral_batch(sptd, buffer, CD_RAW_DATA_SIZE, false, count, no_rearm);
        // firmware without NO_REARM rejects the flag as an invalid CDB field
        if(no_rearm && !capture.count && status.status_code && status.sense_key == 0x05 && status.asc == 0x24 && status.ascq == 0)
        {
            no_rearm = false;
            continue;
        }
        if(status.status_code)
        {
            // the firmware reports a stream discontinuity after transferring the last complete batch or partial batch
            if(status.sense_key != 0x0B || status.asc != 0x11 || status.ascq != 0x11)
                throw_line("spiral B read failed (SCSI: {})", SPTD::StatusMessage(status));
            LOG_R("stream discontinuity (SCSI: {})", SPTD::StatusMessage(status));
            lost = true;
        }
        for(uint32_t i = 0; i < count && capture.count < MAX_TAGES_FRAMES; ++i)
        {
            auto frame = buffer.subspan(i * CD_RAW_DATA_SIZE, CD_RAW_DATA_SIZE);
            auto data = frame.first(CD_DATA_SIZE);
            auto c2 = frame.subspan(CD_DATA_SIZE, CD_C2_SIZE);
            auto sub = frame.last(CD_SUBCODE_SIZE);
            capture.data.insert(capture.data.end(), data.begin(), data.end());
            capture.c2.insert(capture.c2.end(), c2.begin(), c2.end());
            capture.sub.insert(capture.sub.end(), sub.begin(), sub.end());
            ++capture.count;

            // a short C2 burst and missing Q are normal at the entrance to the parallel spiral
            stalled = !tages_position(subcode_extract_q(sub.data())) && c2_bits_count(c2) == CD_DATA_SIZE ? stalled + 1 : 0;
            if(stalled >= 12)
            {
                lost = true;
                break;
            }
        }
        LOGC_RF("{} spiral B frames: {}", spinner_animation(), capture.count);
    }
    LOGC_RF("");
    return !signal.interrupt() && capture.count;
}


export int redumper_spiral_tages(Context &ctx, Options &options)
{
    auto prefix = (std::filesystem::path(options.image_path) / options.image_name).string();
    auto area = find_tages(prefix);
    if(area.markers.empty())
    {
        LOG("no TAGES candidate found");
        return 0;
    }
    LOG("TAGES markers (LBA: {}-{}, count: {})", area.markers.front(), area.markers.back(), area.markers.size());

    if(ctx.disc_type != DiscType::CD)
        throw_line("TAGES capture requires CD media");
    check_spiral_drive(ctx, options);
    prefix += ".tages";
    const char *extensions[] = { ".main.raw", ".c2.raw", ".sub.raw" };
    for(auto extension : extensions)
        if(!options.overwrite && std::filesystem::exists(prefix + extension))
            throw_line("dump already exists (image name: {})", prefix);

    SignalINT signal;
    std::vector<uint8_t> buffer((size_t)options.spiraldrive_batch_size * CD_RAW_DATA_SIZE);
    for(int attempt = 0; attempt < 2 && !signal.interrupt(); ++attempt)
    {
        TagesCapture capture;
        if(!enter_tages(*ctx.sptd, buffer, area.start(), signal, attempt != 0) || !capture_tages(*ctx.sptd, buffer, signal, capture))
            continue;
        if(!confirm_tages(capture, area, ctx.drive_config.c2_shift))
            continue;

        LOG("captured frames: {}", capture.count);

        std::vector<std::fstream> files;
        for(auto extension : extensions)
        {
            files.emplace_back(prefix + extension, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
            files.back().exceptions(std::ios::badbit | std::ios::failbit);
        }

        write_spiral_data(files, ctx.drive_config, 0, capture.data, capture.c2, capture.sub);
        for(auto &file : files)
            file.close();

        int32_t errors_c2 = 0;
        int32_t errors_q = 0;
        for(int32_t i = 0; i < capture.count; ++i)
        {
            if(c2_bits_count(std::span(capture.c2).subspan(i * CD_C2_SIZE, CD_C2_SIZE)))
                ++errors_c2;
            if(!subcode_extract_q(capture.sub.data() + i * CD_SUBCODE_SIZE).isValid())
                ++errors_q;
        }
        LOG("media errors:");
        LOG("  C2: {}", errors_c2);
        LOG("  Q: {}", errors_q);
        return 0;
    }
    if(signal.interrupt())
        signal.raiseDefault();
    throw_line("unable to acquire TAGES spiral B");
}


void read_tages_sectors(std::fstream &main_file, std::fstream &c2_file, int32_t index, int32_t lba, std::span<std::optional<Sector>> sectors)
{
    // include the neighboring frames for sectors that straddle a Q boundary
    std::vector<uint8_t> buffer((sectors.size() + 2) * CD_DATA_SIZE);
    read_entry(main_file, buffer.data(), CD_DATA_SIZE, index, sectors.size() + 2, CD_DATA_SIZE, 0);
    std::fill(sectors.begin(), sectors.end(), std::nullopt);
    // exclude padding beyond the end of the main channel
    main_file.seekg(0, std::ios::end);
    int64_t available = (int64_t)main_file.tellg() - ((int64_t)index - 1) * CD_DATA_SIZE;
    if(main_file.fail())
        throw_line("seek failed");
    std::span<const uint8_t> data(buffer.data(), std::clamp<int64_t>(available, 0, buffer.size()));
    size_t pos = index ? 0 : CD_DATA_SIZE;
    while(pos + CD_DATA_SIZE <= data.size())
    {
        auto sync = std::search(data.begin() + pos, data.end(), std::begin(CD_DATA_SYNC), std::end(CD_DATA_SYNC));
        pos = sync - data.begin();
        if(pos + CD_DATA_SIZE > data.size())
            break;
        Sector sector;
        if(!tages_sector(data.subspan(pos), sector))
        {
            pos += sizeof(CD_DATA_SYNC);
            continue;
        }

        int32_t i = BCDMSF_to_LBA(sector.header.address) - lba;
        int32_t offset = (i + 1) * (int32_t)CD_DATA_SIZE - (int32_t)pos;
        if(i >= 0 && i < (int32_t)sectors.size() && std::abs(offset) < (int32_t)CD_DATA_SIZE && offset % (int32_t)CD_SAMPLE_SIZE == 0)
        {
            // one C2 bit corresponds to one byte of the aligned sector
            uint8_t c2[CD_C2_SIZE];
            read_entry_bit(c2_file, c2, CD_C2_SIZE, index + i, 1, offset, true);
            if(!c2_bits_count(c2))
                sectors[i] = sector;
            pos += CD_DATA_SIZE;
        }
        else
            pos += sizeof(CD_DATA_SYNC);
    }
}


export int redumper_spiral_tages_extract(Context &, Options &options)
{
    auto prefix = (std::filesystem::path(options.image_path) / options.image_name).string();
    auto tages = prefix + ".tages";
    if(!std::filesystem::exists(tages + ".main.raw") && !std::filesystem::exists(tages + ".c2.raw") && !std::filesystem::exists(tages + ".sub.raw"))
        return 0;

    std::fstream tages_main(tages + ".main.raw", std::ios::in | std::ios::binary);
    std::fstream tages_c2(tages + ".c2.raw", std::ios::in | std::ios::binary);
    std::fstream tages_sub(tages + ".sub.raw", std::ios::in | std::ios::binary);
    if(!tages_main || !tages_c2 || !tages_sub)
        throw_line("unable to open capture files (capture: {})", tages);

    auto frames = scale_up(std::filesystem::file_size(tages + ".sub.raw"), CD_SUBCODE_SIZE);
    if(!frames || frames > MAX_TAGES_FRAMES)
        throw_line("invalid TAGES capture length (sectors: {})", frames);
    std::vector<uint8_t> data(std::min<uintmax_t>(frames * CD_DATA_SIZE, std::filesystem::file_size(tages + ".main.raw")));
    std::vector<uint8_t> c2(frames * CD_C2_SIZE);
    if(!data.empty())
        read_entry(tages_main, data.data(), 1, 0, data.size(), 0, 0);
    read_entry(tages_c2, c2.data(), CD_C2_SIZE, 0, frames, 0, 0xFF);
    auto runs = tages_runs(data, c2, 0);
    if(runs.empty())
        throw_line("no complete TAGES sectors to compare");

    std::fstream main_file(prefix + ".main.raw", std::ios::in | std::ios::binary);
    std::fstream c2_file(prefix + ".c2.raw", std::ios::in | std::ios::binary);
    std::fstream sub_file(prefix + ".sub.raw", std::ios::in | std::ios::binary);
    if(!main_file || !c2_file || !sub_file)
        throw_line("unable to open capture files (capture: {})", prefix);

    int32_t count = (int32_t)scale_up(std::filesystem::file_size(prefix + ".sub.raw"), CD_SUBCODE_SIZE);
    std::vector<uint8_t> buffer(256 * CD_SUBCODE_SIZE);
    auto segments = std::get<1>(analyze_spiral_subcode(sub_file, CD_SUBCODE_SIZE, count, buffer));
    // compare runs separately so an overlapping copy on the main spiral cannot hide alternate sectors
    std::stable_sort(runs.begin(), runs.end(), [](const TagesRun &a, const TagesRun &b) { return a.sectors.size() > b.sectors.size(); });
    std::span<const Sector> differing;
    int32_t first = 0;
    for(const auto &run : runs)
    {
        int32_t start = run.start;
        int32_t end = start + (int32_t)run.sectors.size();
        std::vector<std::optional<Sector>> spiral_a(run.sectors.size());
        for(size_t i = 0; i < segments.size(); ++i)
        {
            auto [index, lba] = segments[i];
            int32_t next = i + 1 < segments.size() ? segments[i + 1].first : count;
            int32_t begin = std::max(start, lba);
            int32_t last = std::min(end, lba + (next - index));
            if(begin < last)
                read_tages_sectors(main_file, c2_file, index + (begin - lba), begin, std::span(spiral_a).subspan(begin - start, last - begin));
        }

        first = end;
        int32_t last = start;
        for(int32_t lba = start; lba < end; ++lba)
        {
            const auto &a = spiral_a[lba - start];
            if(!a)
                throw_line("unable to compare spirals (LBA: {})", lba);
            if(std::memcmp(&*a, &run.sectors[lba - start], CD_DATA_SIZE))
            {
                first = std::min(first, lba);
                last = lba;
            }
        }
        if(first != end)
        {
            differing = std::span(run.sectors).subspan(first - start, last - first + 1);
            break;
        }
    }
    auto filename = tages + ".bin";
    if(!options.overwrite && std::filesystem::exists(filename))
        throw_line("file already exists (file: {})", filename);
    if(differing.empty())
    {
        if(options.overwrite && std::filesystem::is_regular_file(filename))
            std::filesystem::remove(filename);
        LOG("protection: none");
        return 0;
    }

    std::ofstream output(filename, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.write((const char *)differing.data(), differing.size_bytes());
    output.close();
    LOG("protection: TAGES parallel spiral, sectors: {}, LBA: {}-{}", differing.size(), first, first + (int32_t)differing.size() - 1);
    return 0;
}
}
