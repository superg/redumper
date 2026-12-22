module;
#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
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

// the last 40 of the 200 marked sectors share a common suffix
constexpr uint8_t TAGES_MARKER[] = { 0, 0, 2, 0 };
constexpr int32_t MARKED_SECTORS = 200;
constexpr int32_t SHARED_SECTORS = 40;
constexpr int32_t SHARED_OFFSET = 632;
// the marker follows the first alternate sector by 41 frames on this layout
constexpr int32_t BEFORE_MARKER = 41;
// a missed jump follows the main spiral indefinitely
constexpr int32_t MAX_TAGES_FRAMES = 640;


bool tages_sector(std::span<const uint8_t> data, Sector &sector)
{
    if(data.size() < CD_DATA_SIZE || std::memcmp(data.data(), CD_DATA_SYNC, sizeof(CD_DATA_SYNC)))
        return false;
    Scrambler::process((uint8_t *)&sector, data.data(), 0, CD_DATA_SIZE);
    return sector.header.mode == 1 && BCDMSF_valid(sector.header.address);
}


std::optional<int32_t> find_tages(const std::string &prefix)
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
    uint8_t suffix[FORM1_DATA_SIZE - SHARED_OFFSET] = { 0 };
    for(size_t segment = 0; segment < segments.size(); ++segment)
    {
        auto [start, lba] = segments[segment];
        int32_t end = segment + 1 < segments.size() ? segments[segment + 1].first : frames;
        int32_t run = 0;
        int32_t previous = 0;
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
                run = q_lba == previous + 1 ? run + 1 : 1;
                previous = q_lba;
                const auto *tail = sector.mode1.user_data + SHARED_OFFSET;
                if(run == MARKED_SECTORS - SHARED_SECTORS + 1)
                    std::memcpy(suffix, tail, sizeof(suffix));
                else if(run > MARKED_SECTORS - SHARED_SECTORS + 1 && std::memcmp(suffix, tail, sizeof(suffix)))
                    run = 0;
                if(run == MARKED_SECTORS)
                    return q_lba - MARKED_SECTORS + 1;
            }
        }
    }
    return std::nullopt;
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


bool enter_tages(SPTD &sptd, std::span<uint8_t> buffer, int32_t marker, SignalINT &signal)
{
    // measured jump window relative to the first marked sector on spiral A
    constexpr int32_t JUMP_WINDOW_START = -94;
    constexpr int32_t JUMP_WINDOW_END = -68;
    // only the last frame of a batch can trigger the jump
    buffer = buffer.first(std::min<size_t>(buffer.size(), (JUMP_WINDOW_END - JUMP_WINDOW_START) * CD_RAW_DATA_SIZE));
    position_tages(sptd, std::max(0, marker - 3064));
    position_tages(sptd, std::max(0, marker - 364));
    std::optional<int32_t> previous;
    for(int32_t read = 0; read < 512 && !signal.interrupt();)
    {
        uint32_t count;
        auto status = read_spiral_batch(sptd, buffer, CD_RAW_DATA_SIZE, false, count);
        if(status.status_code)
            throw_line("approach read failed (SCSI: {})", SPTD::StatusMessage(status));
        for(uint32_t i = 0; i < count; ++i)
        {
            auto lba = tages_position(subcode_extract_q(buffer.data() + (i + 1) * CD_RAW_DATA_SIZE - CD_SUBCODE_SIZE));
            if(lba && previous && *lba == *previous + 1 && i + 1 == count)
            {
                LOGC_RF("{} approaching TAGES area, LBA: {}", spinner_animation(), *lba);
                if(*lba >= marker + JUMP_WINDOW_END)
                    return false;
                if(*lba >= marker + JUMP_WINDOW_START)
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
    int32_t start = 0;
    int32_t count = 0;
    std::vector<uint8_t> data;
    std::vector<uint8_t> c2;
    std::vector<uint8_t> sub;
};


// confirm the alternate path from the marker area, leaving the differing range to extraction
bool confirm_tages(TagesCapture &capture, int32_t marker, uint32_t c2_shift)
{
    std::span<const uint8_t> data(capture.data);
    auto sync = std::search(data.begin(), data.end(), std::begin(CD_DATA_SYNC), std::end(CD_DATA_SYNC));
    if(sync == data.end())
        return false;
    Sector sector;
    size_t offset = sync - data.begin();
    if(!tages_sector(data.subspan(offset), sector))
        return false;
    int32_t first = BCDMSF_to_LBA(sector.header.address);
    if(first > marker - BEFORE_MARKER || first < capture.start - 1 || first > capture.start + 1)
        return false;

    int32_t last = first;
    int32_t alternate = 0;
    uint8_t c2[CD_C2_SIZE] = { 0 };
    offset += CD_DATA_SIZE;
    for(int32_t lba = first + 1; lba < capture.start + capture.count && offset + CD_DATA_SIZE <= data.size(); ++lba, offset += CD_DATA_SIZE)
    {
        if(!tages_sector(data.subspan(offset), sector) || BCDMSF_to_LBA(sector.header.address) != lba)
            continue;
        if(lba >= marker && lba < marker + MARKED_SECTORS)
        {
            if(!std::memcmp(sector.mode1.user_data, TAGES_MARKER, sizeof(TAGES_MARKER)))
                return false;
            ++alternate;
        }
        // raw main and C2 share the drive read offset, so only the C2 shift remains
        size_t c2_bit = offset + (size_t)c2_shift * CHAR_BIT;
        if(c2_bit + CD_DATA_SIZE > capture.c2.size() * CHAR_BIT)
            break;
        bit_copy(c2, 0, capture.c2.data(), c2_bit, CD_DATA_SIZE);
        if(!c2_bits_count(c2))
            last = lba;
    }

    // Q can still be intact on the first damaged sector at the end of spiral B
    if(alternate < 2 || last < marker + MARKED_SECTORS)
        return false;
    capture.count = last + 1 - capture.start;
    return true;
}


bool capture_tages(SPTD &sptd, std::span<uint8_t> buffer, int32_t marker, SignalINT &signal, TagesCapture &capture)
{
    bool lost = false;
    bool damaged = false;
    while(capture.count < MAX_TAGES_FRAMES && !lost && !signal.interrupt())
    {
        uint32_t count;
        auto status = read_spiral_batch(sptd, buffer, CD_RAW_DATA_SIZE, false, count);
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
            auto lba = tages_position(subcode_extract_q(sub.data()));
            if(!capture.count)
            {
                if(!lba || *lba < marker - 160 || *lba > marker - BEFORE_MARKER)
                    return false;
                capture.start = *lba;
            }
            if(lba && *lba != capture.start + capture.count)
            {
                lost = true;
                break;
            }
            // retain the lookahead needed to finish the preceding sector and its shifted C2 bits
            capture.data.insert(capture.data.end(), data.begin(), data.end());
            capture.c2.insert(capture.c2.end(), c2.begin(), c2.end());
            bool bad_frame = !lba && c2_bits_count(c2);
            if(bad_frame && damaged)
            {
                lost = true;
                break;
            }
            damaged = bad_frame;
            capture.sub.insert(capture.sub.end(), sub.begin(), sub.end());
            ++capture.count;
        }
        LOGC_RF("{} spiral B sector: {:6}, LBA: {:>6}", spinner_animation(), capture.count, capture.start + capture.count - 1);
    }
    LOGC_RF("");
    return lost && !signal.interrupt() && capture.count;
}


export int redumper_spiral_tages(Context &ctx, Options &options)
{
    auto prefix = (std::filesystem::path(options.image_path) / options.image_name).string();
    auto marker = find_tages(prefix);
    if(!marker)
    {
        LOG("no TAGES candidate found");
        return 0;
    }
    LOG("TAGES candidate (LBA: {})", *marker);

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
    for(int attempt = 0; attempt < 3 && !signal.interrupt(); ++attempt)
    {
        TagesCapture capture;
        if(!enter_tages(*ctx.sptd, buffer, *marker, signal) || !capture_tages(*ctx.sptd, buffer, *marker, signal, capture))
            continue;
        if(!confirm_tages(capture, *marker, ctx.drive_config.c2_shift))
            continue;

        int32_t end = capture.start + capture.count;
        LOG("tracking lost (LBA: {})", end);
        LOG("captured LBA: [{} .. {}), count: {}", capture.start, end, capture.count);

        std::vector<std::fstream> files;
        for(auto extension : extensions)
        {
            files.emplace_back(prefix + extension, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
            files.back().exceptions(std::ios::badbit | std::ios::failbit);
        }

        int32_t read_offset = ctx.drive_config.read_offset * CD_SAMPLE_SIZE;
        int32_t c2_offset = read_offset + (int32_t)ctx.drive_config.c2_shift * CHAR_BIT;
        size_t data_size = capture.count * CD_DATA_SIZE + std::max(0, read_offset);
        size_t c2_size = capture.count * CD_C2_SIZE + scale_up(std::max(0, c2_offset), (uint32_t)CHAR_BIT);
        write_spiral_data(files, ctx.drive_config, 0, std::span(capture.data).first(std::min(data_size, capture.data.size())), std::span(capture.c2).first(std::min(c2_size, capture.c2.size())),
            std::span(capture.sub).first(capture.count * CD_SUBCODE_SIZE));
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


// spiral B is a continuous capture that starts in the program area
int32_t tages_start(std::fstream &sub_file, int32_t frames)
{
    std::vector<uint8_t> sub(frames * CD_SUBCODE_SIZE);
    read_entry(sub_file, sub.data(), CD_SUBCODE_SIZE, 0, frames, 0, 0);
    std::optional<int32_t> start;
    int32_t positions = 0;
    for(int32_t i = 0; i < frames; ++i)
    {
        auto lba = tages_position(subcode_extract_q(sub.data() + i * CD_SUBCODE_SIZE));
        if(!lba)
            continue;
        if(start && *lba != *start + i)
            throw_line("discontinuous TAGES capture (LBA: {})", *lba);
        start = *lba - i;
        ++positions;
    }
    if(positions < 2)
        throw_line("unable to determine TAGES capture position");
    return *start;
}


std::pair<int32_t, int32_t> read_tages_sectors(std::fstream &main_file, std::fstream &c2_file, int32_t index, int32_t lba, std::span<std::optional<Sector>> sectors)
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
    int32_t alignment = 0;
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
            alignment = offset;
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

    // exclude only sectors that straddle the physical ends of the capture
    int32_t first = lba + (index == 0 && alignment > 0);
    int32_t end = lba + (int32_t)sectors.size();
    int64_t missing = (int64_t)(sectors.size() + 1) * CD_DATA_SIZE - alignment - available;
    if(missing > 0 && missing < CD_DATA_SIZE)
        --end;

    // offset compensation can leave the C2 stream shorter than the main channel
    c2_file.seekg(0, std::ios::end);
    int64_t c2_bits = (int64_t)c2_file.tellg() * CHAR_BIT;
    if(c2_file.fail())
        throw_line("seek failed");
    int64_t c2_frames = (c2_bits + alignment) / CD_DATA_SIZE - index;
    end = lba + (int32_t)std::min<int64_t>(end - lba, c2_frames);
    return { first, end };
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
    int32_t start = tages_start(tages_sub, (int32_t)frames);
    int32_t end = start + (int32_t)frames;
    std::vector<std::optional<Sector>> spiral_b(frames);
    auto [compare_start, compare_end] = read_tages_sectors(tages_main, tages_c2, 0, start, spiral_b);
    if(compare_start >= compare_end)
        throw_line("no complete TAGES sectors to compare");

    std::fstream main_file(prefix + ".main.raw", std::ios::in | std::ios::binary);
    std::fstream c2_file(prefix + ".c2.raw", std::ios::in | std::ios::binary);
    std::fstream sub_file(prefix + ".sub.raw", std::ios::in | std::ios::binary);
    if(!main_file || !c2_file || !sub_file)
        throw_line("unable to open capture files (capture: {})", prefix);

    int32_t count = (int32_t)scale_up(std::filesystem::file_size(prefix + ".sub.raw"), CD_SUBCODE_SIZE);
    std::vector<uint8_t> buffer(256 * CD_SUBCODE_SIZE);
    auto segments = std::get<1>(analyze_spiral_subcode(sub_file, CD_SUBCODE_SIZE, count, buffer));
    std::vector<std::optional<Sector>> spiral_a(frames);
    for(size_t i = 0; i < segments.size(); ++i)
    {
        auto [index, lba] = segments[i];
        int32_t next = i + 1 < segments.size() ? segments[i + 1].first : count;
        int32_t first = std::max(start, lba);
        int32_t last = std::min(end, lba + (next - index));
        if(first < last)
            read_tages_sectors(main_file, c2_file, index + (first - lba), first, std::span(spiral_a).subspan(first - start, last - first));
    }

    int32_t first = end;
    int32_t last = start;
    for(int32_t lba = compare_start; lba < compare_end; ++lba)
    {
        const auto &a = spiral_a[lba - start];
        const auto &b = spiral_b[lba - start];
        if(!a || !b)
            throw_line("unable to compare spirals (LBA: {})", lba);
        if(std::memcmp(&*a, &*b, CD_DATA_SIZE))
        {
            first = std::min(first, lba);
            last = lba;
        }
    }
    auto filename = tages + ".bin";
    if(!options.overwrite && std::filesystem::exists(filename))
        throw_line("file already exists (file: {})", filename);
    if(first == end)
    {
        if(options.overwrite && std::filesystem::is_regular_file(filename))
            std::filesystem::remove(filename);
        LOG("protection: none");
        return 0;
    }

    std::ofstream output(filename, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    for(int32_t lba = first; lba <= last; ++lba)
        output.write((const char *)&*spiral_b[lba - start], CD_DATA_SIZE);
    output.close();
    LOG("protection: TAGES parallel spiral, sectors: {}, LBA: {}-{}", last - first + 1, first, last);
    return 0;
}
}
