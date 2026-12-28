module;
#include <cstdint>
#include <cstring>
#include <format>
#include <utility>
#include <vector>

export module scsi.cmd;

import cd.cd;
import scsi.mmc;
import scsi.sptd;
import utils.endian;
import utils.misc;



namespace gpsxre
{

static const uint32_t READ_CD_C2_SIZES[] = { 0, CD_C2_SIZE, 2 + CD_C2_SIZE, 0 };
static const uint32_t READ_CD_SUB_SIZES[] = { 0, CD_SUBCODE_SIZE, 16, 0, CD_SUBCODE_SIZE, 0, 0, 0 };
static const uint32_t READ_CDDA_SIZES[] = { CD_DATA_SIZE, CD_DATA_SIZE + 16, CD_DATA_SIZE + CD_SUBCODE_SIZE, CD_SUBCODE_SIZE, 0, 0, 0, 0, CD_RAW_DATA_SIZE };


export void strip_response_header(std::vector<uint8_t> &data)
{
    if(data.size() < sizeof(CMD_ParameterListHeader))
        data.clear();
    else
        data.erase(data.begin(), data.begin() + sizeof(CMD_ParameterListHeader));
}


uint16_t parameter_list_size(const CMD_ParameterListHeader *header)
{
    return sizeof(header->data_length) + endian_swap(header->data_length);
}


// sends SCSI command once to get partial data and optionally followed by another command with appropriately sized buffer to get everything
template<typename T>
SPTD::Status cdb_send_receive(SPTD &sptd, std::vector<uint8_t> &response, T &cdb)
{
    SPTD::Status status;

    // some drives expect CSS related calls to be completed in one go
    // otherwise SCSI error is returned, keep this value high
    constexpr uint16_t initial_size = 4096;

    response.resize(initial_size);
    *(uint16_t *)cdb.allocation_length = endian_swap<uint16_t>(response.size());
    status = sptd.sendCommand(&cdb, sizeof(cdb), response.data(), (uint32_t)response.size()).first;
    if(status.status_code)
    {
        response.clear();
    }
    else
    {
        uint16_t response_size = parameter_list_size((CMD_ParameterListHeader *)response.data());
        if(response_size > response.size())
        {
            response.resize(round_up_pow2<uint16_t>(response_size, sizeof(uint32_t)));

            *(uint16_t *)cdb.allocation_length = endian_swap<uint16_t>(response_size);

            status = sptd.sendCommand(&cdb, sizeof(cdb), response.data(), (uint32_t)response.size()).first;
            if(status.status_code)
                response_size = 0;
            // always use the size from the latest read attempt, this fixes some identified KREON issues
            else
                response_size = parameter_list_size((CMD_ParameterListHeader *)response.data());
        }

        response.resize(response_size);
    }

    return status;
}


export SPTD::Status cmd_drive_ready(SPTD &sptd)
{
    CDB6_Generic cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::TEST_UNIT_READY;

    return sptd.sendCommand(&cdb, sizeof(cdb), nullptr, 0).first;
}


export SPTD::Status cmd_inquiry(SPTD &sptd, uint8_t *data, uint32_t data_size, INQUIRY_VPDPageCode page_code, bool command_support_data, bool enable_vital_product_data)
{
    CDB6_Inquiry cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::INQUIRY;
    cdb.command_support_data = command_support_data ? 1 : 0;
    cdb.enable_vital_product_data = enable_vital_product_data ? 1 : 0;
    cdb.page_code = (uint8_t)page_code;

    *(uint16_t *)cdb.allocation_length = endian_swap<uint16_t>(data_size);

    return sptd.sendCommand(&cdb, sizeof(cdb), data, data_size).first;
}


export SPTD::Status cmd_read_capacity(SPTD &sptd, uint32_t &lba, uint32_t &block_length, bool rel_adr, uint32_t address, bool pmi)
{
    CDB10_ReadCapacity cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::READ_CAPACITY;
    cdb.rel_adr = rel_adr ? 1 : 0;
    *(uint32_t *)cdb.address = endian_swap(address);
    cdb.pmi = pmi ? 1 : 0;

    READ_CAPACITY_Response response;

    auto status = sptd.sendCommand(&cdb, sizeof(cdb), &response, sizeof(response)).first;
    if(!status.status_code)
    {
        lba = endian_swap(response.address);
        block_length = endian_swap(response.block_length);
    }

    return status;
}


export SPTD::Status cmd_read_toc(SPTD &sptd, std::vector<uint8_t> &response_data, bool time, READ_TOC_Format format, uint8_t track_number)
{
    response_data.clear();

    CDB10_ReadTOC cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::READ_TOC;
    cdb.time = time ? 1 : 0;
    cdb.format = (uint8_t)format;
    cdb.track_number = track_number;

    return cdb_send_receive(sptd, response_data, cdb);
}


export SPTD::Status cmd_read_disc_structure(SPTD &sptd, std::vector<uint8_t> &response_data, uint8_t media_type, uint32_t address, uint8_t layer_number, READ_DISC_STRUCTURE_Format format,
    uint8_t agid)
{
    SPTD::Status status;

    response_data.clear();

    CDB12_ReadDiscStructure cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::READ_DISC_STRUCTURE;
    cdb.media_type = media_type;
    *(uint32_t *)cdb.address = endian_swap(address);
    cdb.layer_number = layer_number;
    cdb.format = (uint8_t)format;
    cdb.agid = agid;

    status = cdb_send_receive(sptd, response_data, cdb);

    return status;
}


export SPTD::Status cmd_send_key(SPTD &sptd, const uint8_t *data, uint32_t data_size, KEY_KeyClass key_class, KEY_KeyFormat key_format, uint8_t agid)
{
    CDB12_SendKey cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::SEND_KEY;
    cdb.key_class = (uint8_t)key_class;
    cdb.key_format = (uint8_t)key_format;
    cdb.agid = agid;

    std::vector<uint8_t> parameter_list;
    if(data_size)
    {
        parameter_list.resize(sizeof(CMD_ParameterListHeader) + data_size);
        cdb.parameter_list_length = endian_swap<uint16_t>(parameter_list.size());

        auto header = (CMD_ParameterListHeader *)parameter_list.data();
        header->data_length = endian_swap<uint16_t>(parameter_list.size() - sizeof(header->data_length));

        memcpy(parameter_list.data() + sizeof(CMD_ParameterListHeader), data, data_size);
    }

    return sptd.sendCommand(&cdb, sizeof(cdb), parameter_list.empty() ? nullptr : parameter_list.data(), parameter_list.size(), true).first;
}


export SPTD::Status cmd_report_key(SPTD &sptd, std::vector<uint8_t> &response, uint32_t lba, KEY_KeyClass key_class, uint8_t agid, KEY_KeyFormat key_format)
{
    CDB12_ReportKey cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::REPORT_KEY;
    *(uint32_t *)cdb.lba = endian_swap(lba);
    cdb.key_class = (uint8_t)key_class;
    cdb.agid = agid;
    cdb.key_format = (uint8_t)key_format;

    return key_format == KEY_KeyFormat::INVALIDATE_AGID ? sptd.sendCommand(&cdb, sizeof(cdb), nullptr, 0).first : cdb_send_receive(sptd, response, cdb);
}


export SPTD::Status cmd_seek(SPTD &sptd, int32_t lba)
{
    CDB12_Seek cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::SEEK;
    *(int32_t *)cdb.lba = endian_swap(lba);

    return sptd.sendCommand(&cdb, sizeof(cdb), nullptr, 0).first;
}


export SPTD::Status cmd_read(SPTD &sptd, uint8_t *buffer, uint32_t block_size, int32_t start_lba, uint32_t transfer_length, bool force_unit_access)
{
    CDB12_Read cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::READ12;
    cdb.force_unit_access = force_unit_access ? 1 : 0;
    *(int32_t *)cdb.starting_lba = endian_swap(start_lba);
    *(uint32_t *)cdb.transfer_blocks = endian_swap(transfer_length);

    return sptd.sendCommand(&cdb, sizeof(cdb), buffer, block_size * transfer_length).first;
}


SPTD::Status cmd_read_cd_msf(SPTD &sptd, uint8_t *sectors, uint32_t block_size, const MSF &start_msf, const MSF &end_msf, READ_CD_ExpectedSectorType expected_sector_type,
    READ_CD_ErrorField error_field, READ_CD_SubChannel sub_channel, CDB_OperationCode operation_code)
{
    CDB12_ReadCDMSF cdb = {};

    cdb.operation_code = (uint8_t)operation_code;
    cdb.expected_sector_type = (uint8_t)expected_sector_type;
    cdb.starting_msf_m = start_msf.m;
    cdb.starting_msf_s = start_msf.s;
    cdb.starting_msf_f = start_msf.f;
    cdb.ending_msf_m = end_msf.m;
    cdb.ending_msf_s = end_msf.s;
    cdb.ending_msf_f = end_msf.f;
    cdb.error_flags = (uint8_t)error_field;
    cdb.include_edc = expected_sector_type == READ_CD_ExpectedSectorType::CD_DA ? 0 : 1;
    cdb.include_user_data = 1;
    cdb.header_code = expected_sector_type == READ_CD_ExpectedSectorType::CD_DA ? (uint8_t)READ_CD_HeaderCode::NONE : (uint8_t)READ_CD_HeaderCode::ALL;
    cdb.include_sync_data = expected_sector_type == READ_CD_ExpectedSectorType::CD_DA ? 0 : 1;
    cdb.sub_channel_selection = (uint8_t)sub_channel;

    uint32_t transfer_length = MSF_to_LBA(end_msf) - MSF_to_LBA(start_msf);

    return sptd.sendCommand(&cdb, sizeof(cdb), sectors, block_size * transfer_length).first;
}


export SPTD::Status cmd_read_cd_msf(SPTD &sptd, uint8_t *sectors, uint32_t block_size, const MSF &start_msf, const MSF &end_msf, READ_CD_ExpectedSectorType expected_sector_type,
    READ_CD_ErrorField error_field, READ_CD_SubChannel sub_channel)
{
    return cmd_read_cd_msf(sptd, sectors, block_size, start_msf, end_msf, expected_sector_type, error_field, sub_channel, CDB_OperationCode::READ_CD_MSF);
}


export SPTD::Status cmd_read_cd_msf_d5(SPTD &sptd, uint8_t *sectors, uint32_t block_size, const MSF &start_msf, const MSF &end_msf, READ_CD_ExpectedSectorType expected_sector_type,
    READ_CD_ErrorField error_field, READ_CD_SubChannel sub_channel)
{
    return cmd_read_cd_msf(sptd, sectors, block_size, start_msf, end_msf, expected_sector_type, error_field, sub_channel, CDB_OperationCode::READ_CD_MSF_D5);
}


export SPTD::Status cmd_read_cd(SPTD &sptd, uint8_t *sectors, uint32_t block_size, int32_t start_lba, uint32_t transfer_length, READ_CD_ExpectedSectorType expected_sector_type,
    READ_CD_ErrorField error_field, READ_CD_SubChannel sub_channel)
{
    CDB12_ReadCD cdb = {};

    cdb.operation_code = (uint8_t)CDB_OperationCode::READ_CD;
    cdb.expected_sector_type = (uint8_t)expected_sector_type;
    *(int32_t *)cdb.starting_lba = endian_swap(start_lba);
    cdb.transfer_blocks[0] = ((uint8_t *)&transfer_length)[2];
    cdb.transfer_blocks[1] = ((uint8_t *)&transfer_length)[1];
    cdb.transfer_blocks[2] = ((uint8_t *)&transfer_length)[0];
    cdb.error_flags = (uint8_t)error_field;
    cdb.include_edc = expected_sector_type == READ_CD_ExpectedSectorType::CD_DA ? 0 : 1;
    cdb.include_user_data = 1;
    cdb.header_code = expected_sector_type == READ_CD_ExpectedSectorType::CD_DA ? (uint8_t)READ_CD_HeaderCode::NONE : (uint8_t)READ_CD_HeaderCode::ALL;
    cdb.include_sync_data = expected_sector_type == READ_CD_ExpectedSectorType::CD_DA ? 0 : 1;
    cdb.sub_channel_selection = (uint8_t)sub_channel;

    // request exactly what the drive will return: some USB bridges (e.g. ASMedia ASM1153) corrupt
    // data when the allocation length exceeds the actual transfer
    uint32_t sector_size = CD_DATA_SIZE;
    if(error_field == READ_CD_ErrorField::C2)
        sector_size += CD_C2_SIZE;
    else if(error_field == READ_CD_ErrorField::C2_BEB)
        sector_size += CD_C2_SIZE + 2;
    if(sub_channel == READ_CD_SubChannel::Q)
        sector_size += 16;
    else if(sub_channel != READ_CD_SubChannel::NONE)
        sector_size += CD_SUBCODE_SIZE;
    sector_size = std::min(sector_size, block_size);

    return sptd.sendCommand(&cdb, sizeof(cdb), sectors, sector_size * transfer_length).first;
}


// FIXME: pass sectors size in argument
export SPTD::Status cmd_read_cdda(SPTD &sptd, uint8_t *sectors, uint32_t block_size, int32_t start_lba, uint32_t transfer_length, READ_CDDA_SubCode sub_code)
{
    CDB12_ReadCDDA cdb = {};

    cdb.operation_code = (uint8_t)CDB_OperationCode::READ_CDDA;
    *(int32_t *)cdb.starting_lba = endian_swap(start_lba);
    *(uint32_t *)cdb.transfer_blocks = endian_swap(transfer_length);
    cdb.sub_code = (uint8_t)sub_code;

    auto [status, transferred_length] = sptd.sendCommand(&cdb, sizeof(cdb), sectors, block_size * transfer_length);
    if(!status.status_code && transferred_length < READ_CDDA_SIZES[(uint8_t)sub_code] * transfer_length)
        status.status_code = SPTD::HOST_SHORT_TRANSFER;

    // some Prolific USB bridges (e.g. PL2773) take D8 as their own command when the LBA ends in 067B, start one sector earlier to reach the drive
    if(status.status_code == SPTD::HOST_SHORT_TRANSFER && (start_lba & 0xFFFF) == 0x067B)
    {
        const uint32_t sector_size = READ_CDDA_SIZES[(uint8_t)sub_code];
        std::vector<uint8_t> buffer((size_t)block_size * (transfer_length + 1));

        status = cmd_read_cdda(sptd, buffer.data(), block_size, start_lba - 1, transfer_length + 1, sub_code);
        if(!status.status_code)
            memcpy(sectors, buffer.data() + sector_size, (size_t)sector_size * transfer_length);
    }

    return status;
}


export SPTD::Status cmd_plextor_reset(SPTD &sptd)
{
    CDB6_Generic cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::PLEXTOR_RESET;

    return sptd.sendCommand(&cdb, sizeof(cdb), nullptr, 0).first;
}


export SPTD::Status cmd_synchronize_cache(SPTD &sptd)
{
    CDB6_Generic cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::SYNCHRONIZE_CACHE;

    return sptd.sendCommand(&cdb, sizeof(cdb), nullptr, 0).first;
}


export SPTD::Status cmd_set_cd_speed(SPTD &sptd, uint16_t speed)
{
    CDB12_SetCDSpeed cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::SET_CD_SPEED;
    *(uint16_t *)cdb.read_speed = endian_swap(speed);

    return sptd.sendCommand(&cdb, sizeof(cdb), nullptr, 0).first;
}


export SPTD::Status cmd_mediatek_read_cache(SPTD &sptd, uint8_t *buffer, uint32_t offset, uint32_t size)
{
    CDB10_MEDIATEK_ReadCache cdb;
    cdb.operation_code = (uint8_t)CDB_OperationCode::MEDIATEK_READ_CACHE;
    cdb.unknown = 6;
    cdb.offset = endian_swap(offset);
    cdb.size = endian_swap(size);

    return sptd.sendCommand(&cdb, sizeof(cdb), buffer, size).first;
}


export SPTD::Status cmd_get_configuration_current_profile(SPTD &sptd, GET_CONFIGURATION_FeatureCode_ProfileList &current_profile)
{
    CDB10_GetConfiguration cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::GET_CONFIGURATION;
    cdb.requested_type = (uint8_t)GET_CONFIGURATION_RequestedType::ONE;
    cdb.starting_feature_number = 0;

    GET_CONFIGURATION_FeatureHeader feature_header = {};
    uint16_t size = sizeof(feature_header);
    *(uint16_t *)cdb.allocation_length = endian_swap(size);
    auto status = sptd.sendCommand(&cdb, sizeof(cdb), &feature_header, size).first;

    current_profile = (GET_CONFIGURATION_FeatureCode_ProfileList)endian_swap(feature_header.current_profile);

    return status;
}


export SPTD::Status cmd_get_configuration_firmware_information(SPTD &sptd, GET_CONFIGURATION_FirmwareInformationBody *firmware_information)
{
    CDB10_GetConfiguration cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::GET_CONFIGURATION;
    cdb.requested_type = (uint8_t)GET_CONFIGURATION_RequestedType::ONE;
    cdb.starting_feature_number = endian_swap<uint16_t>(0x10C);

    uint16_t size = sizeof(GET_CONFIGURATION_FeatureHeader) + sizeof(GET_CONFIGURATION_FeatureDescriptor) + sizeof(GET_CONFIGURATION_FirmwareInformationBody);
    *(uint16_t *)cdb.allocation_length = endian_swap(size);
    std::vector<uint8_t> buffer(size);

    auto status = sptd.sendCommand(&cdb, sizeof(cdb), buffer.data(), buffer.size()).first;

    GET_CONFIGURATION_FeatureHeader feature_header = {};
    memcpy(&feature_header, buffer.data(), sizeof(GET_CONFIGURATION_FeatureHeader));
    if(!status.status_code && feature_header.data_length == 4)
    {
        status.status_code = SPTD::HOST_SHORT_TRANSFER;
        return status;
    }

    memcpy(firmware_information, buffer.data() + sizeof(GET_CONFIGURATION_FeatureHeader) + sizeof(GET_CONFIGURATION_FeatureDescriptor), sizeof(*firmware_information));

    return status;
}


SPTD::Status cmd_get_configuration(SPTD &sptd)
{
    CDB10_GetConfiguration cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::GET_CONFIGURATION;
    cdb.requested_type = (uint8_t)GET_CONFIGURATION_RequestedType::ALL;
    cdb.starting_feature_number = 0;

    uint16_t size = std::numeric_limits<uint16_t>::max();
    *(uint16_t *)cdb.allocation_length = endian_swap(size);
    std::vector<uint8_t> buffer(size);

    auto status = sptd.sendCommand(&cdb, sizeof(cdb), buffer.data(), buffer.size()).first;

    auto feature_header = (GET_CONFIGURATION_FeatureHeader *)buffer.data();
    uint32_t fds_size = endian_swap(feature_header->data_length) - (sizeof(GET_CONFIGURATION_FeatureHeader) - sizeof(feature_header->data_length));
    uint8_t *fds_start = buffer.data() + sizeof(GET_CONFIGURATION_FeatureHeader);
    uint8_t *fds_end = fds_start + fds_size;

    // FIXME: support more than 0xFFFF size?

    for(auto fds = (GET_CONFIGURATION_FeatureDescriptor *)fds_start;
        (uint8_t *)fds + sizeof(GET_CONFIGURATION_FeatureDescriptor) <= fds_end && (uint8_t *)fds + sizeof(GET_CONFIGURATION_FeatureDescriptor) + fds->additional_length <= fds_end;
        fds = (GET_CONFIGURATION_FeatureDescriptor *)((uint8_t *)fds + sizeof(GET_CONFIGURATION_FeatureDescriptor) + fds->additional_length))
    {
        // std::cout << endian_swap(fds->feature_code) << std::endl;
    }

    return status;
}


export SPTD::Status cmd_kreon_get_security_sector(SPTD &sptd, std::vector<uint8_t> &response_data, uint8_t ss_val)
{
    // AD 00 FF 02 FD FF FE 00 08 00 xx C0
    CDB12_ReadDiscStructure cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::READ_DISC_STRUCTURE;
    *(uint32_t *)cdb.address = endian_swap<uint32_t>(0xFF02FDFF);
    cdb.layer_number = 0xFE;
    *(uint16_t *)cdb.allocation_length = endian_swap<uint16_t>((uint16_t)response_data.size());
    cdb.reserved2 = ss_val;
    cdb.control = 0xC0;

    return sptd.sendCommand(&cdb, sizeof(cdb), response_data.data(), response_data.size()).first;
}


export SPTD::Status cmd_kreon_set_lock_state(SPTD &sptd, KREON_LockState lock_state)
{
    // FF 08 01 01 (Legacy)
    // FF 08 01 11 xx
    CDB10_KREON_SetLockState cdb = {};
    cdb.operation_code = 0xFF;
    cdb.unknown1 = 0x08;
    cdb.unknown2 = 0x01;
    if(lock_state == KREON_LockState::LEGACY)
    {
        cdb.lock_mode = 0x01;
    }
    else
    {
        cdb.lock_mode = 0x11;
        cdb.extended = (uint8_t)lock_state;
    }

    return sptd.sendCommand(&cdb, sizeof(cdb), nullptr, 0).first;
}


export SPTD::Status cmd_start_stop_unit(SPTD &sptd, uint8_t load_eject, uint8_t start)
{
    CDB6_StartStopUnit cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::START_STOP_UNIT;
    cdb.load_eject = load_eject;
    cdb.start = start;

    return sptd.sendCommand(&cdb, sizeof(cdb), nullptr, 0).first;
}


export SPTD::Status cmd_flash_tsst(SPTD &sptd, const uint8_t *data, uint32_t data_size, uint8_t unknown1, FLASH_TSST_Mode mode)
{
    CDB12_FlashTSST cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::TSST_FLASH_FIRMWARE;
    cdb.unknown1 = unknown1;
    cdb.mode = (uint8_t)mode;

    return sptd.sendCommand(&cdb, sizeof(cdb), (void *)data, data_size, true).first;
}


export SPTD::Status cmd_write_buffer(SPTD &sptd, const uint8_t *data, uint32_t data_size, WRITE_BUFFER_Mode mode, uint8_t buffer_id, uint32_t buffer_offset, uint32_t parameter_list_length)
{
    CDB10_WriteBuffer cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::WRITE_BUFFER;
    cdb.mode = (uint8_t)mode;
    cdb.buffer_id = buffer_id;
    cdb.buffer_offset[0] = ((uint8_t *)&buffer_offset)[2];
    cdb.buffer_offset[1] = ((uint8_t *)&buffer_offset)[1];
    cdb.buffer_offset[2] = ((uint8_t *)&buffer_offset)[0];
    cdb.parameter_list_length[0] = ((uint8_t *)&parameter_list_length)[2];
    cdb.parameter_list_length[1] = ((uint8_t *)&parameter_list_length)[1];
    cdb.parameter_list_length[2] = ((uint8_t *)&parameter_list_length)[0];

    return sptd.sendCommand(&cdb, sizeof(cdb), (void *)data, data_size, true).first;
}


export SPTD::Status cmd_read_buffer(SPTD &sptd, uint8_t *data, uint32_t data_size, READ_BUFFER_Mode mode, uint8_t buffer_id, uint32_t buffer_offset, uint32_t allocation_length)
{
    CDB10_ReadBuffer cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::READ_BUFFER;
    cdb.mode = (uint8_t)mode;
    cdb.buffer_id = buffer_id;
    cdb.buffer_offset[0] = ((uint8_t *)&buffer_offset)[2];
    cdb.buffer_offset[1] = ((uint8_t *)&buffer_offset)[1];
    cdb.buffer_offset[2] = ((uint8_t *)&buffer_offset)[0];
    cdb.allocation_length[0] = ((uint8_t *)&allocation_length)[2];
    cdb.allocation_length[1] = ((uint8_t *)&allocation_length)[1];
    cdb.allocation_length[2] = ((uint8_t *)&allocation_length)[0];

    return sptd.sendCommand(&cdb, sizeof(cdb), data, data_size).first;
}


export SPTD::Status cmd_read_omnidrive(SPTD &sptd, uint8_t *buffer, uint32_t block_size, int32_t address, uint32_t transfer_length, OmniDrive_DiscType disc_type, bool raw_addressing, bool fua,
    bool descramble, OmniDrive_Subchannels subchannels, bool c2)
{
    CDB12_ReadOmniDrive cdb = {};
    cdb.operation_code = (uint8_t)CDB_OperationCode::READ_OMNIDRIVE;
    cdb.disc_type = (uint8_t)disc_type;
    cdb.raw_addressing = raw_addressing ? 1 : 0;
    cdb.fua = fua ? 1 : 0;
    cdb.descramble = descramble ? 1 : 0;
    cdb.subchannels = (uint8_t)subchannels;
    cdb.c2 = c2 ? 1 : 0;
    *(int32_t *)cdb.address = endian_swap(address);
    *(uint32_t *)cdb.transfer_blocks = endian_swap(transfer_length);

    auto [status, transferred] = sptd.sendCommand(&cdb, sizeof(cdb), buffer, block_size * transfer_length);

    if(!status.status_code && transferred != block_size * transfer_length)
        status.status_code = SPTD::HOST_SHORT_TRANSFER;

    return status;
}


export SPTD::Status cmd_spiraldrive(SPTD &sptd, uint8_t *buffer, uint32_t buffer_size, SpiralDrive_Operation operation, uint16_t timeout, int32_t value, uint32_t *transferred_size = nullptr,
    bool no_rearm = false)
{
    constexpr uint32_t NO_REARM = 0x01000000;
    CDB12_SpiralDrive cdb;
    cdb.operation_code = (uint8_t)CDB_OperationCode::SPIRALDRIVE;
    cdb.operation = (uint8_t)operation;
    cdb.timeout = endian_swap(timeout);
    cdb.value = endian_swap(value);
    cdb.flags = operation == SpiralDrive_Operation::READ && no_rearm ? endian_swap(NO_REARM) : 0;

    auto [status, transferred_length] = sptd.sendCommand(&cdb, sizeof(cdb), buffer, buffer_size);
    // a caller that takes the transferred size handles a short transfer itself
    if(transferred_size != nullptr)
        *transferred_size = transferred_length;
    else if(!status.status_code && transferred_length != buffer_size)
        status.status_code = SPTD::HOST_SHORT_TRANSFER;

    return status;
}

}
