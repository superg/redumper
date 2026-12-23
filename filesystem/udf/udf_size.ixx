module;
#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>

export module filesystem.udf_size;



export namespace gpsxre::udf
{

// anchors are recorded at two of: LBA 256, N - 256 and N, where N is the last sector of the volume
constexpr uint32_t ANCHOR_DISTANCE = 256;


// volume size worked out from the descriptors of sectors fed in ascending order
struct VolumeSize
{
    std::optional<uint32_t> reserve_end;
    uint32_t partition_end = 0;
    std::optional<uint32_t> anchor_last;
    uint32_t searched = 0;


    constexpr void primary_anchor(uint32_t reserve_vds_location, uint32_t reserve_vds_length, uint32_t sector_size)
    {
        uint64_t end = 0;
        if(reserve_vds_length && sector_size)
            end = reserve_vds_location + ((uint64_t)reserve_vds_length + sector_size - 1) / sector_size;

        reserve_end = end > std::numeric_limits<uint32_t>::max() ? 0 : (uint32_t)end;
    }


    constexpr void partition(uint32_t end)
    {
        partition_end = std::max(partition_end, end);
    }


    constexpr void anchor(uint32_t lba)
    {
        anchor_last = lba;
    }


    // readable sector that is neither an anchor nor a partition descriptor
    constexpr void sector(uint32_t lba)
    {
        if(auto end = metadata_end(); end && lba == *end + searched)
            ++searched;
    }


    // first sector after the partition and the reserve volume descriptor sequence
    constexpr std::optional<uint32_t> metadata_end() const
    {
        if(!reserve_end || !partition_end)
            return std::nullopt;

        uint32_t end = std::max(partition_end, *reserve_end);

        return end > std::numeric_limits<uint32_t>::max() - 2 * ANCHOR_DISTANCE ? std::nullopt : std::make_optional(end);
    }


    // sectors count, known once a trailing anchor passed
    constexpr std::optional<uint32_t> count() const
    {
        auto end = metadata_end();
        if(!end || !anchor_last || *anchor_last < partition_end)
            return std::nullopt;

        // an anchor followed by the reserve volume descriptor sequence is the N - 256 one
        return *anchor_last < *end ? *anchor_last + ANCHOR_DISTANCE + 1 : *anchor_last + 1;
    }


    constexpr bool search_failed() const
    {
        return !count() && searched > ANCHOR_DISTANCE;
    }


    // how far to read: the sectors count, or one sector past the last readable sector while the trailing anchor is searched
    constexpr std::optional<uint32_t> limit() const
    {
        if(auto c = count(); c)
            return c;

        auto end = metadata_end();
        if(!end || search_failed())
            return std::nullopt;

        return *end + searched + 1;
    }
};

}
