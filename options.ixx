module;
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include "throw_line.hh"

export module options;

import utils.logger;
import utils.misc;
import utils.strings;



namespace gpsxre
{

export struct Options
{
    std::string command;
    std::string arguments;

    bool help;
    bool version;
    bool verbose;
    bool list_recommended_drives;
    bool list_all_drives;
    bool auto_eject;
    bool skeleton;
    bool debug;

    std::string image_path;
    std::string image_name;
    bool overwrite;
    std::unique_ptr<std::string> disc_type;
    bool force_split;
    bool leave_unchanged;

    std::string drive;
    std::unique_ptr<std::string> drive_type;
    std::unique_ptr<int> drive_read_offset;
    std::unique_ptr<int> drive_c2_shift;
    std::unique_ptr<int> drive_pregap_start;
    std::unique_ptr<std::string> drive_read_method;
    std::unique_ptr<std::string> drive_sector_order;
    bool auto_detect;
    std::unique_ptr<double> speed;
    int retries;
    bool refine_subchannel;
    bool refine_sector_mode;
    std::unique_ptr<std::string> cd_continue;
    std::unique_ptr<int> lba_start;
    std::unique_ptr<int> lba_end;
    bool lba_end_by_subcode;
    bool force_qtoc;
    bool legacy_subs;
    std::string skip;
    int skip_fill;
    bool filesystem_trim;
    bool plextor_skip_leadin;
    int plextor_leadin_retries;
    bool plextor_leadin_force_store;
    bool mediatek_skip_leadout;
    int mediatek_leadout_retries;
    bool generic_skip_leadin;
    bool kreon_partial_ss;
    bool dvd_raw;
    bool bd_raw;
    bool force_omnidrive;
    bool disable_cdtext;
    bool correct_offset_shift;
    bool offset_shift_relocate;
    std::unique_ptr<int> force_offset;
    int audio_silence_threshold;
    std::unique_ptr<int> dump_write_offset;
    std::unique_ptr<int> dump_read_size;
    bool spiraldrive_dreamcast;
    bool spiraldrive_dreamcast_disable;
    bool spiraldrive_faketoc_disable;
    int spiraldrive_leadout_sectors;
    int spiraldrive_batch_size;
    std::string spiraldrive_capture;
    bool spiraldrive_positional;
    bool overread_leadout;
    bool force_unscrambled;
    bool force_refine;
    std::string firmware;
    bool force_flash;
    bool drive_test_skip_plextor_leadin;
    bool drive_test_skip_cache_read;
    std::string drive_test_reference;
    std::unique_ptr<std::string> host_certificate;
    std::unique_ptr<std::string> host_private_key;
    bool skip_subcode_desync;
    bool rings;
    int cdr_error_threshold;
    int scsi_timeout;

    // built-in defaults for numeric options, shared by the constructor and printUsage() so help shows the compile-time default rather than an argv override
    static constexpr int retries_default = 0;
    static constexpr int skip_fill_default = 0x55;
    static constexpr int plextor_leadin_retries_default = 4;
    static constexpr int mediatek_leadout_retries_default = 32;
    static constexpr int audio_silence_threshold_default = 32;
    static constexpr int cdr_error_threshold_default = 16;
    static constexpr int scsi_timeout_default = 50000;
    static constexpr int SPIRALDRIVE_LEADOUT_SECTORS_DEFAULT = 100;
    static constexpr int SPIRALDRIVE_BATCH_SIZE_DEFAULT = 16;


    Options(int argc, const char *argv[])
        : help(false)
        , version(false)
        , verbose(false)
        , list_recommended_drives(false)
        , list_all_drives(false)
        , auto_eject(false)
        , skeleton(false)
        , debug(false)
        , overwrite(false)
        , force_split(false)
        , leave_unchanged(false)
        , auto_detect(false)
        , retries(retries_default)
        , refine_subchannel(false)
        , refine_sector_mode(false)
        , lba_end_by_subcode(false)
        , force_qtoc(false)
        , legacy_subs(false)
        , skip_fill(skip_fill_default)
        , filesystem_trim(false)
        , plextor_skip_leadin(false)
        , plextor_leadin_retries(plextor_leadin_retries_default)
        , plextor_leadin_force_store(false)
        , mediatek_skip_leadout(false)
        , mediatek_leadout_retries(mediatek_leadout_retries_default)
        , generic_skip_leadin(false)
        , kreon_partial_ss(false)
        , dvd_raw(false)
        , bd_raw(false)
        , force_omnidrive(false)
        , disable_cdtext(false)
        , correct_offset_shift(false)
        , offset_shift_relocate(false)
        , audio_silence_threshold(audio_silence_threshold_default)
        , spiraldrive_dreamcast(false)
        , spiraldrive_dreamcast_disable(false)
        , spiraldrive_faketoc_disable(false)
        , spiraldrive_leadout_sectors(SPIRALDRIVE_LEADOUT_SECTORS_DEFAULT)
        , spiraldrive_batch_size(SPIRALDRIVE_BATCH_SIZE_DEFAULT)
        , spiraldrive_positional(false)
        , overread_leadout(false)
        , force_unscrambled(false)
        , force_refine(false)
        , force_flash(false)
        , drive_test_skip_plextor_leadin(false)
        , drive_test_skip_cache_read(false)
        , skip_subcode_desync(false)
        , rings(false)
        , cdr_error_threshold(cdr_error_threshold_default)
        , scsi_timeout(scsi_timeout_default)
    {
        for(int i = 1; i < argc; ++i)
            arguments += str_quoted_if_space(argv[i]) + " ";
        if(!arguments.empty())
            arguments.pop_back();

        std::string *s_value = nullptr;
        int *i_value = nullptr;
        double *d_value = nullptr;
        for(int i = 1; i < argc; ++i)
        {
            std::string o(argv[i]);

            // option
            if(o[0] == '-')
            {
                std::string key;
                auto value_pos = o.find("=");
                if(value_pos == std::string::npos)
                {
                    key = o;
                    o.clear();
                }
                else
                {
                    key = std::string(o, 0, value_pos);
                    o = std::string(o, value_pos + 1);
                }

                if(s_value == nullptr && i_value == nullptr)
                {
                    if(key == "--help" || key == "-h")
                        help = true;
                    else if(key == "--version")
                        version = true;
                    else if(key == "--verbose")
                        verbose = true;
                    else if(key == "--list-recommended-drives")
                        list_recommended_drives = true;
                    else if(key == "--list-all-drives")
                        list_all_drives = true;
                    else if(key == "--auto-eject")
                        auto_eject = true;
                    else if(key == "--skeleton")
                        skeleton = true;
                    else if(key == "--debug")
                        debug = true;
                    else if(key == "--image-path")
                        s_value = &image_path;
                    else if(key == "--image-name")
                        s_value = &image_name;
                    else if(key == "--overwrite")
                        overwrite = true;
                    else if(key == "--disc-type")
                    {
                        disc_type = std::make_unique<std::string>();
                        s_value = disc_type.get();
                    }
                    else if(key == "--force-split")
                        force_split = true;
                    else if(key == "--leave-unchanged")
                        leave_unchanged = true;
                    else if(key == "--drive")
                        s_value = &drive;
                    else if(key == "--drive-type")
                    {
                        drive_type = std::make_unique<std::string>();
                        s_value = drive_type.get();
                    }
                    else if(key == "--drive-read-offset")
                    {
                        drive_read_offset = std::make_unique<int>();
                        i_value = drive_read_offset.get();
                    }
                    else if(key == "--drive-c2-shift")
                    {
                        drive_c2_shift = std::make_unique<int>();
                        i_value = drive_c2_shift.get();
                    }
                    else if(key == "--drive-pregap-start")
                    {
                        drive_pregap_start = std::make_unique<int>();
                        i_value = drive_pregap_start.get();
                    }
                    else if(key == "--drive-read-method")
                    {
                        drive_read_method = std::make_unique<std::string>();
                        s_value = drive_read_method.get();
                    }
                    else if(key == "--drive-sector-order")
                    {
                        drive_sector_order = std::make_unique<std::string>();
                        s_value = drive_sector_order.get();
                    }
                    else if(key == "--auto-detect")
                        auto_detect = true;
                    else if(key == "--speed")
                    {
                        speed = std::make_unique<double>();
                        d_value = speed.get();
                    }
                    else if(key == "--retries")
                        i_value = &retries;
                    else if(key == "--refine-subchannel")
                        refine_subchannel = true;
                    else if(key == "--refine-sector-mode")
                        refine_sector_mode = true;
                    else if(key == "--continue")
                    {
                        cd_continue = std::make_unique<std::string>();
                        s_value = cd_continue.get();
                    }
                    else if(key == "--lba-start")
                    {
                        lba_start = std::make_unique<int>();
                        i_value = lba_start.get();
                    }
                    else if(key == "--lba-end")
                    {
                        lba_end = std::make_unique<int>();
                        i_value = lba_end.get();
                    }
                    else if(key == "--lba-end-by-subcode")
                        lba_end_by_subcode = true;
                    else if(key == "--force-qtoc")
                        force_qtoc = true;
                    else if(key == "--legacy-subs")
                        legacy_subs = true;
                    else if(key == "--skip")
                        s_value = &skip;
                    else if(key == "--skip-fill")
                        i_value = &skip_fill;
                    else if(key == "--filesystem-trim")
                        filesystem_trim = true;
                    else if(key == "--plextor-skip-leadin")
                        plextor_skip_leadin = true;
                    else if(key == "--plextor-leadin-retries")
                        i_value = &plextor_leadin_retries;
                    else if(key == "--plextor-leadin-force-store")
                        plextor_leadin_force_store = true;
                    else if(key == "--mediatek-skip-leadout")
                        mediatek_skip_leadout = true;
                    else if(key == "--mediatek-leadout-retries")
                        i_value = &mediatek_leadout_retries;
                    else if(key == "--generic-skip-leadin")
                        generic_skip_leadin = true;
                    else if(key == "--kreon-partial-ss")
                        kreon_partial_ss = true;
                    else if(key == "--dvd-raw")
                        dvd_raw = true;
                    else if(key == "--bd-raw")
                        bd_raw = true;
                    else if(key == "--force-omnidrive")
                        force_omnidrive = true;
                    else if(key == "--disable-cdtext")
                        disable_cdtext = true;
                    else if(key == "--correct-offset-shift")
                        correct_offset_shift = true;
                    else if(key == "--offset-shift-relocate")
                        offset_shift_relocate = true;
                    else if(key == "--force-offset")
                    {
                        force_offset = std::make_unique<int>();
                        i_value = force_offset.get();
                    }
                    else if(key == "--audio-silence-threshold")
                        i_value = &audio_silence_threshold;
                    else if(key == "--dump-write-offset")
                    {
                        dump_write_offset = std::make_unique<int>();
                        i_value = dump_write_offset.get();
                    }
                    else if(key == "--dump-read-size")
                    {
                        dump_read_size = std::make_unique<int>();
                        i_value = dump_read_size.get();
                    }
                    else if(key == "--spiraldrive-dreamcast")
                        spiraldrive_dreamcast = true;
                    else if(key == "--spiraldrive-dreamcast-disable")
                        spiraldrive_dreamcast_disable = true;
                    else if(key == "--spiraldrive-faketoc-disable")
                        spiraldrive_faketoc_disable = true;
                    else if(key == "--spiraldrive-leadout-sectors")
                        i_value = &spiraldrive_leadout_sectors;
                    else if(key == "--spiraldrive-batch-size")
                        i_value = &spiraldrive_batch_size;
                    else if(key == "--spiraldrive-capture")
                        s_value = &spiraldrive_capture;
                    else if(key == "--spiraldrive-positional")
                        spiraldrive_positional = true;
                    else if(key == "--overread-leadout")
                        overread_leadout = true;
                    else if(key == "--force-unscrambled")
                        force_unscrambled = true;
                    else if(key == "--force-refine")
                        force_refine = true;
                    else if(key == "--firmware")
                        s_value = &firmware;
                    else if(key == "--force-flash")
                        force_flash = true;
                    else if(key == "--drive-test-skip-plextor-leadin")
                        drive_test_skip_plextor_leadin = true;
                    else if(key == "--drive-test-skip-cache-read")
                        drive_test_skip_cache_read = true;
                    else if(key == "--drive-test-reference")
                        s_value = &drive_test_reference;
                    else if(key == "--host-certificate")
                    {
                        host_certificate = std::make_unique<std::string>();
                        s_value = host_certificate.get();
                    }
                    else if(key == "--host-private-key")
                    {
                        host_private_key = std::make_unique<std::string>();
                        s_value = host_private_key.get();
                    }
                    else if(key == "--skip-subcode-desync")
                        skip_subcode_desync = true;
                    else if(key == "--rings")
                        rings = true;
                    else if(key == "--cdr-error-threshold")
                        i_value = &cdr_error_threshold;
                    else if(key == "--scsi-timeout")
                        i_value = &scsi_timeout;
                    // unknown option
                    else
                    {
                        throw_line("unknown option ({})", key);
                    }
                }
                else
                    throw_line("option value expected ({})", argv[i - 1]);
            }

            if(!o.empty())
            {
                if(s_value != nullptr)
                {
                    *s_value = o;
                    s_value = nullptr;
                }
                else if(i_value != nullptr)
                {
                    *i_value = str_to_int(o);
                    i_value = nullptr;
                }
                else if(d_value != nullptr)
                {
                    *d_value = str_to_double(o);
                    d_value = nullptr;
                }
                else
                {
                    if(command.empty())
                        command = o;
                    else
                        throw_line("command already provided ({})", command);
                }
            }
        }
    }


    static std::string_view helpKeys()
    {
        return "--help,-h";
    }


    void printUsage()
    {
        LOG("usage: redumper [command] [options]");
        LOG("");

        LOG("COMMANDS:");
        LOG("\tdisc          \taggregate mode that does everything (default)");
        LOG("\tdump          \tdumps disc to primary dump files");
        LOG("\tspiral::dump  \tdumps the physical CD stream using SpiralDrive firmware");
        LOG("\tspiral::tages \tscans a physical CD capture and dumps the secondary TAGES spiral when detected");
        LOG("\tspiral::tages::extract\textracts the differing part of the secondary TAGES spiral to .tages.bin");
        LOG("\tspiral::wobble\tdumps the Q subchannel and wobble envelope of the physical CD stream using SpiralDrive firmware and demodulates the wobble data");
        LOG("\tspiral::dreamcast\tenables or disables GD-ROM HD session using SpiralDrive firmware");
        LOG("\tspiral::faketoc\tenables or disables the fixed one-track TOC that replaces the disc TOC using SpiralDrive firmware");
        LOG("\tspiral::refine\tcreates or refines redumper output files from a physical CD capture");
        LOG("\tdump::extra   \tdumps extended disc areas such as lead-in and lead-out using specific drives");
        LOG("\trefine        \trefines dump files by re-reading the disc");
        LOG("\trepair        \trepairs erroneous data sectors of dump files using their ECC");
        LOG("\trepair::reset \tmarks data sectors of dump files with mismatching ECC or EDC as erroneous");
        LOG("\tdvdkey        \textracts DVD CSS keys from the disc or cracks title keys on region mismatch");
        LOG("\teject         \tejects drive tray");
        LOG("\tdvdisokey     \tcracks DVD CSS keys directly from iso dump, no drive required");
        LOG("\tprotection    \tscans dump files for protections");
        LOG("\tsplit         \tgenerates BIN/CUE track split from dump files");
        LOG("\thash          \toutputs XML DAT hash entries (CUE/BIN or ISO)");
        LOG("\tinfo          \toutputs basic image information (CUE/BIN or ISO)");
        LOG("\tskeleton      \tgenerates image file with zeroed content");
        LOG("\tflash::mt1339 \tflashes MT1339 drive firmware");
        LOG("\tflash::mt1959 \tflashes MT1959 drive firmware");
        LOG("\tflash::sd616  \tflashes SD-616F/T drive firmware");
        LOG("\tflash::plextor\tflashes PLEXTOR drive firmware");
        LOG("\ttools::fixmsf       \trepairs sectors with invalid sync or MSF addresses");
        LOG("\ttools::fixmsf::shift\treorders sectors using their MSF addresses");
        LOG("\ttools::trim         \ttrims a raw CD image to its ISO9660 volume size");
        LOG("");

        LOG("OPTIONS:");
        LOG("\t(general)");
        LOG("\t{}                       \tprint usage", helpKeys());
        LOG("\t--version                       \tprint version");
        LOG("\t--verbose                       \tverbose output");
        LOG("\t--list-recommended-drives       \tlist recommended drives");
        LOG("\t--list-all-drives               \tlist all supported drives");
        LOG("\t--auto-eject                    \tauto eject after dump");
        LOG("\t--skeleton                      \tgenerate skeleton after dump");
        LOG("\t--drive=VALUE                   \tdrive to use, first available drive with disc, if not provided");
        LOG("\t--speed=VALUE                   \tdrive read speed, optimal drive speed will be used if not provided");
        LOG("\t--retries=VALUE                 \tnumber of sector retries in case of SCSI/C2 error (default: {})", retries_default);
        LOG("\t--image-path=VALUE              \tdump files base directory");
        LOG("\t--image-name=VALUE              \tdump files prefix, autogenerated in dump mode if not provided");
        LOG("\t--overwrite                     \toverwrites previously generated dump files");
        LOG("\t--disc-type=VALUE               \toverride detected disc type (current profile), possible values: CD, DVD, BLURAY, BLURAY-R, HD-DVD");
        LOG("");
        LOG("\t(drive configuration)");
        LOG("\t--drive-type=VALUE              \toverride drive type, possible values: GENERIC, PLEXTOR, MTK2, MTK2B, MTK3, MTK8A, MTK8B, MTK8C");
        LOG("\t--drive-read-offset=VALUE       \toverride drive read offset");
        LOG("\t--drive-c2-shift=VALUE          \toverride drive C2 shift");
        LOG("\t--drive-pregap-start=VALUE      \toverride drive pre-gap start LBA");
        LOG("\t--drive-read-method=VALUE       \toverride drive read method, possible values: BE, D8");
        LOG("\t--drive-sector-order=VALUE      \toverride drive sector order, possible values: DATA_C2_SUB, DATA_SUB_C2, DATA_SUB, DATA_C2");
        LOG("\t--auto-detect                   \tattempt to automatically detect drive sector order for generic drives");
        LOG("");
        LOG("\t(drive specific)");
        LOG("\t--plextor-skip-leadin           \tskip dumping lead-in using negative range");
        LOG("\t--plextor-leadin-retries=VALUE  \tmaximum number of lead-in retries per session (default: {})", plextor_leadin_retries_default);
        LOG("\t--plextor-leadin-force-store    \tstore unverified lead-in");
        LOG("\t--mediatek-skip-leadout         \tskip extracting lead-out from drive cache");
        LOG("\t--mediatek-leadout-retries      \tnumber of preceding lead-out sector reads to fill up the cache (default: {})", mediatek_leadout_retries_default);
        LOG("\t--generic-skip-leadin           \tskip dumping lead-in for negative offset discs on generic drives");
        LOG("\t--kreon-partial-ss              \tget minimal security sector (fixes bad firmware)");
        LOG("\t--dvd-raw                       \tdump raw DVD sectors (OmniDrive)");
        LOG("\t--bd-raw                        \tdump raw BD sectors (OmniDrive)");
        LOG("\t--force-omnidrive               \tforce OmniDrive mode (if drive enclosure overwrites drive inquiry)");
        LOG("\t--disable-cdtext                \tdisable CD-TEXT reading");
        LOG("");
        LOG("\t(offset)");
        LOG("\t--force-offset=VALUE            \toverride offset autodetection and use supplied value");
        LOG("\t--audio-silence-threshold=VALUE \tmaximum absolute sample value to treat it as silence (default: {})", audio_silence_threshold_default);
        LOG("\t--correct-offset-shift          \tcorrect disc write offset shift");
        LOG("\t--offset-shift-relocate         \tdon't merge offset groups with non-matching LBA");
        LOG("");
        LOG("\t(split)");
        LOG("\t--force-split                   \tforce track split with errors");
        LOG("\t--leave-unchanged               \tdon't replace erroneous sectors with generated ones");
        LOG("\t--force-qtoc                    \tforce QTOC based track split");
        LOG("\t--legacy-subs                   \treplicate DIC style subchannel based track split");
        LOG("\t--skip-fill=VALUE               \tfill byte value for skipped sectors (default: 0x{:02X})", skip_fill_default);
        LOG("\t--filesystem-trim               \ttrim data track to filesystem size (ISO9660: all media, UDF: DVD and later)");
        LOG("");
        LOG("\t(drive test)");
        LOG("\t--drive-test-skip-plextor-leadin\tskip testing for PLEXTOR negative lead-in range access");
        LOG("\t--drive-test-skip-cache-read    \tskip testing for MEDIATEK cache read command (F1)");
        LOG("\t--drive-test-reference=VALUE    \tonly detect drive read offset and C2 shift (disc with C2 errors), VALUE is the prefix of error free dump files of the disc");
        LOG("");
        LOG("\t(SpiralDrive)");
        LOG("\t--spiraldrive-dreamcast         \tenable GD-ROM HD session before disc commands, spiral::dump: continue past SD lead-out");
        LOG("\t--spiraldrive-dreamcast-disable \tdisable GD-ROM HD session");
        LOG("\t--spiraldrive-faketoc-disable   \tdisable fake TOC");
        LOG("\t--spiraldrive-leadout-sectors=VALUE\tnumber of lead-out sectors to overread (default: {})", SPIRALDRIVE_LEADOUT_SECTORS_DEFAULT);
        LOG("\t--spiraldrive-batch-size=VALUE  \tnumber of frames per read command (default: {})", SPIRALDRIVE_BATCH_SIZE_DEFAULT);
        LOG("\t--spiraldrive-capture=VALUE     \tcapture files prefix to refine the image from (default: image prefix)");
        LOG("	--spiraldrive-positional        	place capture stretches whose addresses repeat along the spiral by frame count");
        LOG("");
        LOG("\t(miscellaneous)");
        LOG("\t--continue=VALUE                \tcontinue \"disc\" command starting from VALUE command");
        LOG("\t--lba-start=VALUE               \tLBA to start dumping from");
        LOG("\t--lba-end=VALUE                 \tLBA to stop dumping at (everything before the value), useful for discs with fake TOC");
        LOG("\t--lba-end-by-subcode            \tDynamically determine LBA end by the last session subcode");
        LOG("\t--refine-subchannel             \tin addition to SCSI/C2, refine subchannel");
        LOG("\t--refine-sector-mode            \tupdate sector data only if whole sector is C2 error free");
        LOG("\t--skip=VALUE                    \tLBA ranges of sectors to skip");
        LOG("\t--dump-write-offset=VALUE       \toffset hint for data sectors read using BE method");
        LOG("\t--dump-read-size=VALUE          \tnumber of sectors to read at once on initial dump, DVD only");
        LOG("\t--overread-leadout              \tdo not limit lead-out to the first hundred sectors, read until drive returns SCSI error");
        LOG("\t--force-unscrambled             \tdo not attempt to read data sectors as audio (BE read method only)");
        LOG("\t--force-refine                  \tdo not check TOC when refining a disc");
        LOG("\t--firmware=VALUE                \tfirmware filename");
        LOG("\t--force-flash                   \tskip drive vendor/model verification when flashing firmware (WARNING: can brick your drive)");
        LOG("\t--skip-subcode-desync           \tskip storing sectors with mismatching subcode Q absolute MSF");
        LOG("\t--rings                         \tenable filesystem based rings detection");
        LOG("\t--cdr-error-threshold=VALUE     \tmaximum number of trailing C2 errors allowed on a CD-R (default: {})", cdr_error_threshold_default);
        LOG("\t--scsi-timeout=VALUE            \tSCSI command timeout, milliseconds (default: {})", scsi_timeout_default);
    }
};

}
