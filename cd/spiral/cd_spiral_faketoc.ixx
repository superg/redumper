module;
#include "throw_line.hh"



export module cd.spiral.faketoc;

import common;
import drive;
import options;
import scsi.cmd;
import scsi.mmc;
import scsi.sptd;
import utils.logger;



namespace gpsxre
{

export int redumper_spiral_faketoc(Context &ctx, Options &options)
{
    int exit_code = 0;

    if(!is_spiraldrive_firmware(ctx.drive_config))
        throw_line("drive is not running SpiralDrive firmware");

    bool enable = !options.spiraldrive_faketoc_disable;

    // the drive only stores a flag, the TOC of a recognized disc stays until its next recognition
    LOG("{} fake TOC, applies from the next disc recognition", enable ? "enabling" : "disabling");
    if(auto status = cmd_spiraldrive(*ctx.sptd, nullptr, 0, SpiralDrive_Operation::FAKE_TOC, 0, enable); status.status_code)
        throw_line("failed to {} fake TOC, SCSI ({})", enable ? "enable" : "disable", SPTD::StatusMessage(status));

    return exit_code;
}

}
