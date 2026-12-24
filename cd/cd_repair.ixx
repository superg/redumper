module;
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <vector>
#include "throw_line.hh"

export module cd.repair;

import cd.cd;
import cd.cdrom;
import cd.common;
import cd.ecc;
import cd.edc;
import cd.scrambler;
import common;
import options;
import utils.file_io;
import utils.logger;



namespace gpsxre
{

constexpr uint32_t HEADER_SAMPLE = offsetof(Sector, header) / CD_SAMPLE_SIZE;
constexpr uint32_t SUBHEADER_SAMPLE = offsetof(Sector, mode2.xa.sub_header) / CD_SAMPLE_SIZE;
constexpr uint32_t FORM2_EDC_SAMPLE = offsetof(Sector, mode2.xa.form2.edc) / CD_SAMPLE_SIZE;


// error free headers of one mode in a run of data sectors, by sector index in the run
struct ModeRun
{
    uint32_t first;
    uint32_t last;
    uint8_t mode;
};


// run of consecutive data sectors, some of them damaged, between error free headers that share one address flow
struct DataRun
{
    SyncRecord record;
    std::vector<ModeRun> modes;
};


struct DataAnalysis
{
    std::vector<DataRun> runs;
    uint32_t samples_count;

    // error free mode 2 form 2 sectors by their EDC, mastering can leave it zeroed
    uint32_t form2_edc_filled;
    uint32_t form2_edc_zeroed;
};


struct RepairStatistics
{
    uint32_t errors;
    uint32_t repaired;
    uint32_t failed;
    uint32_t no_ecc;
    uint32_t known_fields;
};


bool state_error(State state)
{
    return state == State::ERROR_SKIP || state == State::ERROR_C2;
}


int64_t run_position(const DataRun &run, int64_t index)
{
    return sample_offset_r2a(run.record.sample_offset) + index * CD_DATA_SIZE_SAMPLES;
}


// one pass over scrambled samples, collects runs of data sectors found by sync with their modes and mode 2 form 2 EDC statistics
DataAnalysis analyze_data_sectors(std::fstream &scm_fs, std::fstream &state_fs, uint32_t samples_count)
{
    constexpr uint32_t BATCH_SIZE = CD_DATA_SIZE_SAMPLES * 1024;

    DataAnalysis analysis;
    analysis.samples_count = samples_count;
    analysis.form2_edc_filled = 0;
    analysis.form2_edc_zeroed = 0;

    std::vector<uint32_t> samples(BATCH_SIZE);
    std::vector<State> state(BATCH_SIZE);

    std::vector<SyncRecord> records;
    std::vector<std::vector<ModeRun>> modes;

    uint32_t sync_search = 0;
    // sample index in the mode 2 sector that is followed up to its form 2 EDC, sector size when there is none
    uint32_t sector_sample = CD_DATA_SIZE_SAMPLES;

    for(uint32_t offset = 0; offset < samples_count; offset += BATCH_SIZE)
    {
        uint32_t size = std::min(BATCH_SIZE, samples_count - offset);
        read_entry(scm_fs, (uint8_t *)samples.data(), CD_SAMPLE_SIZE, offset, size, 0, 0);
        read_entry(state_fs, (uint8_t *)state.data(), sizeof(State), offset, size, 0, (uint8_t)State::ERROR_SKIP);

        for(uint32_t i = 0; i < size; ++i)
        {
            auto sample = (const uint8_t *)&samples[i];

            // a sector cut off by the end of the file is not a data sector
            if(sync_search_update(sync_search, samples[i], state[i]) && offset + i - HEADER_SAMPLE + CD_DATA_SIZE_SAMPLES <= samples_count)
            {
                Sector::Header header;
                Scrambler::process((uint8_t *)&header, sample, HEADER_SAMPLE * CD_SAMPLE_SIZE, sizeof(header));

                sync_records_add(records, header.address, offset + i);
                if(modes.size() < records.size())
                    modes.emplace_back();

                uint32_t index = records.back().count - 1;
                auto &m = modes.back();
                if(m.empty() || m.back().mode != header.mode)
                    m.push_back({ index, index, header.mode });
                else
                    m.back().last = index;

                sector_sample = header.mode == 2 ? HEADER_SAMPLE : CD_DATA_SIZE_SAMPLES;
            }
            else if(sector_sample < CD_DATA_SIZE_SAMPLES)
            {
                if(state_error(state[i]))
                    sector_sample = CD_DATA_SIZE_SAMPLES;
                else if(sector_sample == SUBHEADER_SAMPLE)
                {
                    Sector::SubHeader sub_header;
                    Scrambler::process((uint8_t *)&sub_header, sample, sector_sample * CD_SAMPLE_SIZE, sizeof(sub_header));
                    if(!(sub_header.submode & (uint8_t)CDXAMode::FORM2))
                        sector_sample = CD_DATA_SIZE_SAMPLES;
                }
                else if(sector_sample == FORM2_EDC_SAMPLE)
                {
                    uint32_t edc;
                    Scrambler::process((uint8_t *)&edc, sample, sector_sample * CD_SAMPLE_SIZE, sizeof(edc));
                    if(edc)
                        ++analysis.form2_edc_filled;
                    else
                        ++analysis.form2_edc_zeroed;
                }
            }

            if(sector_sample < CD_DATA_SIZE_SAMPLES)
                ++sector_sample;
        }
    }

    // a single sector is a false sync
    for(uint32_t i = 0; i < records.size(); ++i)
        if(records[i].count > 1)
            analysis.runs.push_back({ records[i], modes[i] });

    return analysis;
}


DataAnalysis analyze_image(std::fstream &scm_fs, std::fstream &state_fs, const std::filesystem::path &scm_path)
{
    LOG_F("analyzing... ");
    auto time_start = std::chrono::high_resolution_clock::now();
    auto analysis = analyze_data_sectors(scm_fs, state_fs, (uint32_t)(std::filesystem::file_size(scm_path) / CD_SAMPLE_SIZE));
    auto time_stop = std::chrono::high_resolution_clock::now();
    LOG("done (time: {}s)", std::chrono::duration_cast<std::chrono::seconds>(time_stop - time_start).count());
    LOG("");

    if(analysis.runs.empty())
        LOG("no data sectors found");
    else
    {
        LOG("data sectors configuration: ");
        for(auto const &r : analysis.runs)
        {
            std::string modes;
            for(auto const &m : r.modes)
                modes += std::format("{}{}", modes.empty() ? "" : ", ", m.mode);

            LOG("  LBA: [{:6} .. {:6}), count: {:6}, offset: {:+}, mode: {}", r.record.lba, r.record.lba + (int32_t)r.record.count, r.record.count,
                r.record.sample_offset - lba_to_sample(r.record.lba, 0), modes);
        }

        if(analysis.form2_edc_filled || analysis.form2_edc_zeroed)
            LOG("mode 2 form 2 EDC: {} (filled: {}, zeroed: {})", analysis.form2_edc_zeroed > analysis.form2_edc_filled ? "zeroed" : "filled", analysis.form2_edc_filled, analysis.form2_edc_zeroed);
    }
    LOG("");

    return analysis;
}


void sector_read(std::fstream &scm_fs, std::fstream &state_fs, int64_t position, Sector &sector, std::span<State> state)
{
    read_entry(state_fs, (uint8_t *)state.data(), sizeof(State), position, state.size(), 0, (uint8_t)State::ERROR_SKIP);
    read_entry(scm_fs, (uint8_t *)&sector, CD_SAMPLE_SIZE, position, CD_DATA_SIZE_SAMPLES, 0, 0);
}


bool sector_state_errors(std::fstream &state_fs, int64_t position)
{
    std::array<State, CD_DATA_SIZE_SAMPLES> state;
    read_entry(state_fs, (uint8_t *)state.data(), sizeof(State), position, state.size(), 0, (uint8_t)State::ERROR_SKIP);

    return std::any_of(state.begin(), state.end(), state_error);
}


// modes the sector can have by the error free headers around it, one inside a mode run and two between mode runs
std::vector<uint8_t> sector_modes(const std::vector<ModeRun> &modes, int32_t index)
{
    std::vector<uint8_t> candidates;

    // the last mode run that starts at or before the sector
    uint32_t i = 0;
    while(i + 1 < modes.size() && (int32_t)modes[i + 1].first <= index)
        ++i;

    candidates.push_back(modes[i].mode);
    if(index > (int32_t)modes[i].last && i + 1 < modes.size())
        candidates.push_back(modes[i + 1].mode);

    return candidates;
}


// one subheader copy is enough, a form 2 sector taken for form 1 gets corrected into a different sector,
// an erroneous copy has no say next to an error free one
bool sector_form2(const Sector &sector, bool erroneous, bool erroneous_copy)
{
    uint8_t submode = 0;
    if(!erroneous || erroneous_copy)
        submode |= sector.mode2.xa.sub_header.submode;
    if(!erroneous_copy || erroneous)
        submode |= sector.mode2.xa.sub_header_copy.submode;

    return submode & (uint8_t)CDXAMode::FORM2;
}


// corrects the sector by ECC in each of the modes and takes the first result that EDC confirms
bool sector_correct(Sector &sector, std::span<const uint8_t, CD_DATA_SIZE> erasures, std::span<const uint8_t> modes)
{
    bool corrected = false;

    // a zeroed mode 2 sector has zero EDC and parity, which confirm nothing, so its mode and form have to be known from error free data,
    // otherwise an empty form 2 sector with a damaged subheader or a mode 0 sector would pass for it
    auto subheader = erasures.subspan(offsetof(Sector, mode2.xa.sub_header), 2 * sizeof(Sector::SubHeader));
    bool zeroed_allowed = modes.size() == 1 && std::all_of(subheader.begin(), subheader.end(), [](uint8_t e) { return !e; });

    for(uint32_t i = 0; i < modes.size() && !corrected; ++i)
    {
        uint8_t mode = modes[i];
        if(mode != 1 && mode != 2 || mode == 2 && sector_form2(sector, subheader.front(), subheader.back()))
            continue;

        // mode 2 form 1 parity covers a zeroed header, the non-compliant one covers the header like mode 1
        uint32_t attempts = mode == 2 ? 2 : 1;
        for(uint32_t attempt = 0; attempt < attempts && !corrected; ++attempt)
        {
            Sector s = sector;
            s.header.mode = mode;

            bool zero_address = mode == 2 && !attempt;
            if(ecc_correct(s, erasures, zero_address) && !(mode == 2 && sector_form2(s, false, false)) && edc_valid(s) && (mode == 1 || edc_stored(s) || zeroed_allowed))
            {
                sector = s;
                corrected = true;
            }
        }
    }

    return corrected;
}


// a sector on the edge of a run is only a candidate, nothing of it is written or counted unless ECC and EDC confirm it
void repair_sector(RepairStatistics &statistics, std::fstream &scm_fs, std::fstream &state_fs, const DataRun &run, int32_t index, bool edge, bool verbose)
{
    int64_t position = run_position(run, index);
    int32_t lba = run.record.lba + index;

    Sector sector_file;
    std::array<State, CD_DATA_SIZE_SAMPLES> state;
    sector_read(scm_fs, state_fs, position, sector_file, state);

    uint32_t error_samples = std::count_if(state.begin(), state.end(), state_error);
    if(!error_samples)
        return;

    Sector sector;
    Scrambler::process((uint8_t *)&sector, (uint8_t *)&sector_file, 0, CD_DATA_SIZE);

    MSF address = LBA_to_BCDMSF(lba);
    bool header_flagged = state_error(state[HEADER_SAMPLE]);

    // an error free header that is not of this address flow means the edge is not a sector of the run
    if(edge && !header_flagged && (memcmp(&sector.header.address, &address, sizeof(address)) || sector.header.mode > 2))
        return;

    std::vector<uint8_t> modes;
    if(!header_flagged && sector.header.mode <= 2)
        modes.push_back(sector.header.mode);
    else
        modes = sector_modes(run.modes, index);

    std::array<uint8_t, CD_DATA_SIZE> erasures;
    for(uint32_t i = 0; i < erasures.size(); ++i)
        erasures[i] = state_error(state[i / CD_SAMPLE_SIZE]);

    // fields that ECC does not cover are known by their type, sync is constant, address follows the run and mode follows the headers around
    std::array<bool, HEADER_SAMPLE + 1> known;
    for(uint32_t i = 0; i < HEADER_SAMPLE; ++i)
    {
        known[i] = state_error(state[i]);
        if(known[i])
            std::copy_n(CD_DATA_SYNC + i * CD_SAMPLE_SIZE, CD_SAMPLE_SIZE, sector.sync + i * CD_SAMPLE_SIZE);
    }
    known[HEADER_SAMPLE] = header_flagged && modes.size() == 1;
    if(header_flagged)
    {
        sector.header.address = address;
        if(modes.size() == 1)
            sector.header.mode = modes.front();
    }
    std::fill_n(erasures.begin(), (HEADER_SAMPLE + 1) * CD_SAMPLE_SIZE, 0);

    bool corrected = sector_correct(sector, erasures, modes);
    if(!corrected && edge)
        return;

    bool known_fields = false;
    if(corrected)
    {
        Scrambler::process((uint8_t *)&sector_file, (uint8_t *)&sector, 0, CD_DATA_SIZE);
        state.fill(State::SUCCESS);
    }
    else
    {
        Sector sector_known;
        Scrambler::process((uint8_t *)&sector_known, (uint8_t *)&sector, 0, CD_DATA_SIZE);
        for(uint32_t i = 0; i < known.size(); ++i)
            if(known[i])
            {
                std::copy_n((uint8_t *)&sector_known + i * CD_SAMPLE_SIZE, CD_SAMPLE_SIZE, (uint8_t *)&sector_file + i * CD_SAMPLE_SIZE);
                state[i] = State::SUCCESS;
                known_fields = true;
            }
    }

    if(corrected || known_fields)
    {
        write_entry(scm_fs, (uint8_t *)&sector_file, CD_SAMPLE_SIZE, position, CD_DATA_SIZE_SAMPLES, 0);
        write_entry(state_fs, (uint8_t *)state.data(), sizeof(State), position, state.size(), 0);
    }

    ++statistics.errors;
    std::string message;
    if(corrected)
    {
        ++statistics.repaired;
        message = std::format("repaired (mode: {})", sector.header.mode);
    }
    else
    {
        if(known_fields)
            ++statistics.known_fields;

        // form 2 only by an error free subheader copy, the subheader of an unreadable sector is noise
        bool erroneous = state_error(state[SUBHEADER_SAMPLE]);
        bool erroneous_copy = state_error(state[SUBHEADER_SAMPLE + 1]);
        bool form2 = sector_form2(sector, erroneous, erroneous_copy) && !(erroneous && erroneous_copy);
        if(modes.size() == 1 && (modes.front() == 0 || modes.front() == 2 && form2))
        {
            ++statistics.no_ecc;
            message = std::format("no ECC (mode: {})", modes.front() == 2 ? "2 form 2" : "0");
        }
        else
        {
            ++statistics.failed;
            message = "not repairable";
        }

        if(known_fields)
            message += ", known fields written";
    }

    if(verbose)
        LOG("[LBA: {:6}] {}, error samples: {}", lba, message, error_samples);
}


void image_open(std::fstream &scm_fs, std::fstream &state_fs, const std::filesystem::path &scm_path, const std::filesystem::path &state_path)
{
    scm_fs.open(scm_path, std::fstream::in | std::fstream::out | std::fstream::binary);
    if(!scm_fs.is_open())
        throw_line("unable to open file ({})", scm_path.filename().string());

    state_fs.open(state_path, std::fstream::in | std::fstream::out | std::fstream::binary);
    if(!state_fs.is_open())
        throw_line("unable to open file ({})", state_path.filename().string());
}


export int redumper_repair(Context &ctx, Options &options)
{
    int exit_code = 0;

    auto image_prefix = (std::filesystem::path(options.image_path) / options.image_name).string();
    std::filesystem::path scm_path(image_prefix + ".scram");
    std::filesystem::path state_path(image_prefix + ".state");

    std::fstream scm_fs;
    std::fstream state_fs;
    image_open(scm_fs, state_fs, scm_path, state_path);

    auto analysis = analyze_image(scm_fs, state_fs, scm_path);

    RepairStatistics statistics;
    statistics.errors = 0;
    statistics.repaired = 0;
    statistics.failed = 0;
    statistics.no_ecc = 0;
    statistics.known_fields = 0;

    uint32_t sectors_count = 0;
    for(uint32_t i = 0; i < analysis.runs.size(); ++i)
    {
        auto const &run = analysis.runs[i];
        int32_t count = run.record.count;
        sectors_count += count;

        // damaged sectors on the edges of the run have no error free sync, the erroneous sectors up to the neighbor runs are the candidates
        int64_t limit_start = i ? run_position(analysis.runs[i - 1], analysis.runs[i - 1].record.count) : 0;
        int64_t limit_end = i + 1 < analysis.runs.size() ? run_position(analysis.runs[i + 1], 0) : analysis.samples_count;

        int32_t index_start = 0;
        while(run_position(run, index_start - 1) >= limit_start && sector_state_errors(state_fs, run_position(run, index_start - 1)))
            --index_start;
        int32_t index_end = count;
        while(run_position(run, index_end + 1) <= limit_end && sector_state_errors(state_fs, run_position(run, index_end)))
            ++index_end;

        for(int32_t index = index_start; index < index_end; ++index)
            repair_sector(statistics, scm_fs, state_fs, run, index, index < 0 || index >= count, options.verbose);
    }

    if(options.verbose && statistics.errors)
        LOG("");
    LOG("data sectors: {}", sectors_count);
    LOG("sectors with errors: {}", statistics.errors);
    LOG("  repaired: {}", statistics.repaired);
    LOG("  not repairable: {}", statistics.failed);
    LOG("  no ECC: {}", statistics.no_ecc);
    LOG("  known fields written: {}", statistics.known_fields);

    return exit_code;
}


// returns what does not match in an error free sector, empty if everything matches
std::string sector_mismatch(const Sector &sector, bool form2_edc_zeroed)
{
    std::string mismatch;

    if(sector.header.mode == 1 || sector.header.mode == 2)
    {
        if(sector.header.mode == 2 && sector.mode2.xa.sub_header.submode & (uint8_t)CDXAMode::FORM2)
        {
            // a zeroed EDC is an error on a disc that fills it
            if(!edc_valid(sector) && (sector.mode2.xa.form2.edc || !form2_edc_zeroed))
                mismatch = sector.mode2.xa.form2.edc ? "EDC" : "zeroed EDC";
        }
        else
        {
            if(ecc_verify(sector) == ECCStatus::INVALID)
                mismatch = "ECC";
            if(!edc_valid(sector))
                mismatch += mismatch.empty() ? "EDC" : ", EDC";
        }
    }

    return mismatch;
}


export int redumper_repair_reset(Context &ctx, Options &options)
{
    int exit_code = 0;

    auto image_prefix = (std::filesystem::path(options.image_path) / options.image_name).string();
    std::filesystem::path scm_path(image_prefix + ".scram");
    std::filesystem::path state_path(image_prefix + ".state");

    std::fstream scm_fs;
    std::fstream state_fs;
    image_open(scm_fs, state_fs, scm_path, state_path);

    auto analysis = analyze_image(scm_fs, state_fs, scm_path);
    bool form2_edc_zeroed = analysis.form2_edc_zeroed > analysis.form2_edc_filled;

    uint32_t sectors_count = 0;
    uint32_t reset_count = 0;
    for(auto const &run : analysis.runs)
    {
        sectors_count += run.record.count;

        for(uint32_t index = 0; index < run.record.count; ++index)
        {
            int64_t position = run_position(run, index);

            Sector sector;
            std::array<State, CD_DATA_SIZE_SAMPLES> state;
            sector_read(scm_fs, state_fs, position, sector, state);
            if(std::any_of(state.begin(), state.end(), state_error))
                continue;

            Scrambler::process((uint8_t *)&sector, (uint8_t *)&sector, 0, CD_DATA_SIZE);
            auto mismatch = sector_mismatch(sector, form2_edc_zeroed);
            if(mismatch.empty())
                continue;

            state.fill(State::ERROR_SKIP);
            write_entry(state_fs, (uint8_t *)state.data(), sizeof(State), position, state.size(), 0);
            ++reset_count;

            if(options.verbose)
                LOG("[LBA: {:6}] state reset, mismatch: {}", run.record.lba + (int32_t)index, mismatch);
        }
    }

    if(options.verbose && reset_count)
        LOG("");
    LOG("data sectors: {}", sectors_count);
    LOG("sectors reset: {}", reset_count);

    return exit_code;
}

}
