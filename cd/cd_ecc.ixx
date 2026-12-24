module;
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

export module cd.ecc;

import cd.cd;
import cd.cdrom;
import utils.galois;



namespace gpsxre
{

// ECMA-130 Annex A, Reed-Solomon Product-like Code over the sector bytes that follow the sync
// every P and Q codeword ends with two parity bytes, which corrects one error at an unknown position or two at known positions

export enum class ECCStatus : uint8_t
{
    VALID,
    // mode 2 form 1 parity calculated over the header instead of zeroes
    NON_COMPLIANT,
    INVALID
};


constexpr uint32_t ECC_BLOCK_SIZE = sizeof(Sector) - offsetof(Sector, header);
constexpr uint32_t ECC_CODEWORD_SIZE_MAX = 45;
constexpr uint32_t ECC_PARITY_SIZE = 2;

using ECCBlock = std::array<uint8_t, ECC_BLOCK_SIZE>;


struct ECCCode
{
    // number of codewords
    uint32_t count;
    // data bytes of a codeword
    uint32_t length;
    // distance between the first data bytes of two codeword pairs
    uint32_t start;
    // distance between two data bytes of a codeword
    uint32_t step;
};

const ECCCode ECC_P = { 86, 24, 2, 86 };
const ECCCode ECC_Q = { 52, 43, 86, 88 };
const ECCCode *const ECC_CODES[] = { &ECC_P, &ECC_Q };

const GF256 ECC_GF(0x11D);


// products of every field element and alpha, the syndrome calculation is the hot path of sector verification
std::array<uint8_t, 0x100> ecc_alpha_products()
{
    std::array<uint8_t, 0x100> products;
    for(uint32_t i = 0; i < products.size(); ++i)
        products[i] = ECC_GF.mul(i, ECC_GF.exp[1]);

    return products;
}

const std::array<uint8_t, 0x100> ECC_ALPHA_PRODUCTS = ecc_alpha_products();


struct ECCSyndrome
{
    uint8_t s0;
    uint8_t s1;
};


// block offsets of the codeword bytes, data bytes followed by the two parity bytes
std::span<const uint16_t> ecc_codeword_offsets(std::span<uint16_t, ECC_CODEWORD_SIZE_MAX> offsets, const ECCCode &code, uint32_t codeword)
{
    uint32_t size = code.count * code.length;

    uint32_t offset = (codeword >> 1) * code.start + (codeword & 1);
    for(uint32_t i = 0; i < code.length; ++i)
    {
        offsets[i] = offset;

        offset += code.step;
        if(offset >= size)
            offset -= size;
    }
    offsets[code.length] = size + codeword;
    offsets[code.length + 1] = size + code.count + codeword;

    return offsets.first(code.length + ECC_PARITY_SIZE);
}


// s0 is the sum of the codeword bytes and s1 the sum weighted by alpha powers that descend to zero at the last byte, both are zero for a valid codeword
ECCSyndrome ecc_syndrome(std::span<const uint8_t> block, std::span<const uint16_t> offsets)
{
    ECCSyndrome syndrome;
    syndrome.s0 = 0;
    syndrome.s1 = 0;

    for(auto o : offsets)
    {
        syndrome.s0 ^= block[o];
        syndrome.s1 = ECC_ALPHA_PRODUCTS[syndrome.s1] ^ block[o];
    }

    return syndrome;
}


// corrects two codeword bytes at known positions
void ecc_solve_erasures(std::span<uint8_t> block, std::span<const uint16_t> offsets, ECCSyndrome syndrome, uint32_t first, uint32_t second)
{
    uint32_t last = (uint32_t)offsets.size() - 1;
    uint8_t weight_first = ECC_GF.exp[last - first];
    uint8_t weight_second = ECC_GF.exp[last - second];

    uint8_t error_first = ECC_GF.div(syndrome.s1 ^ ECC_GF.mul(syndrome.s0, weight_second), weight_first ^ weight_second);
    block[offsets[first]] ^= error_first;
    block[offsets[second]] ^= syndrome.s0 ^ error_first;
}


ECCBlock ecc_block_load(const Sector &sector, bool zero_address)
{
    ECCBlock block;
    memcpy(block.data(), &sector.header, block.size());
    if(zero_address)
        std::fill_n(block.begin(), sizeof(sector.header), 0);

    return block;
}


void ecc_block_store(Sector &sector, const ECCBlock &block, bool zero_address)
{
    uint32_t skip = zero_address ? sizeof(sector.header) : 0;
    memcpy((uint8_t *)&sector.header + skip, block.data() + skip, block.size() - skip);
}


bool ecc_block_valid(const ECCBlock &block)
{
    bool valid = true;

    std::array<uint16_t, ECC_CODEWORD_SIZE_MAX> offsets_buffer;
    for(auto code : ECC_CODES)
        for(uint32_t i = 0; i < code->count && valid; ++i)
        {
            auto syndrome = ecc_syndrome(block, ecc_codeword_offsets(offsets_buffer, *code, i));
            valid = !syndrome.s0 && !syndrome.s1;
        }

    return valid;
}


// returns true if codeword bytes or erasure flags changed
bool ecc_correct_codeword(ECCBlock &block, ECCBlock &erasures, std::span<const uint16_t> offsets)
{
    uint32_t erasures_count = 0;
    uint32_t erasure_positions[ECC_PARITY_SIZE];
    for(uint32_t i = 0; i < offsets.size(); ++i)
        if(erasures[offsets[i]])
        {
            if(erasures_count < ECC_PARITY_SIZE)
                erasure_positions[erasures_count] = i;
            ++erasures_count;
        }

    auto syndrome = ecc_syndrome(block, offsets);

    bool valid = !syndrome.s0 && !syndrome.s1;
    bool corrected = false;
    if(!valid && erasures_count == ECC_PARITY_SIZE)
    {
        ecc_solve_erasures(block, offsets, syndrome, erasure_positions[0], erasure_positions[1]);
        corrected = true;
    }
    // one error, its value is s0 and its weight is s1 / s0
    else if(syndrome.s0 && syndrome.s1)
    {
        uint32_t weight = (ECC_GF.log[syndrome.s1] - ECC_GF.log[syndrome.s0] + 255) % 255;
        if(weight < offsets.size())
        {
            auto offset = offsets[offsets.size() - 1 - weight];

            // an error outside the flagged bytes means more errors than the codeword can locate
            if(!erasures_count || erasures[offset])
            {
                block[offset] ^= syndrome.s0;
                corrected = true;
            }
        }
    }

    // every byte of a consistent codeword is trusted
    if((valid || corrected) && erasures_count)
        for(auto o : offsets)
            erasures[o] = 0;

    return corrected || valid && erasures_count;
}


// calculates P and Q parity of a mode 1 or mode 2 form 1 sector
export void ecc_generate(Sector &sector)
{
    bool zero_address = sector.header.mode == 2;
    auto block = ecc_block_load(sector, zero_address);

    // Q covers P parity, so P comes first
    std::array<uint16_t, ECC_CODEWORD_SIZE_MAX> offsets_buffer;
    for(auto code : ECC_CODES)
        for(uint32_t i = 0; i < code->count; ++i)
        {
            auto offsets = ecc_codeword_offsets(offsets_buffer, *code, i);

            block[offsets[code->length]] = 0;
            block[offsets[code->length + 1]] = 0;
            ecc_solve_erasures(block, offsets, ecc_syndrome(block, offsets), code->length, code->length + 1);
        }

    ecc_block_store(sector, block, zero_address);
}


export ECCStatus ecc_verify(const Sector &sector)
{
    ECCStatus status = ECCStatus::INVALID;

    bool zero_address = sector.header.mode == 2;
    if(ecc_block_valid(ecc_block_load(sector, zero_address)))
        status = ECCStatus::VALID;
    // [PSX] On multi-track discs with zeroed Form2 EDC, the last sector of the data track has ECC calculated with a non-zeroed header
    else if(zero_address && ecc_block_valid(ecc_block_load(sector, false)))
        status = ECCStatus::NON_COMPLIANT;

    return status;
}


// corrects the sector if that makes every codeword consistent, erasures flag the sector bytes that are known to be unreliable
// a consistent result can still be wrong when a codeword holds more errors than it can correct, EDC tells
export bool ecc_correct(Sector &sector, std::span<const uint8_t, CD_DATA_SIZE> erasures_sector, bool zero_address)
{
    auto block = ecc_block_load(sector, zero_address);

    ECCBlock erasures;
    std::copy_n(erasures_sector.begin() + offsetof(Sector, header), erasures.size(), erasures.begin());
    if(zero_address)
        std::fill_n(erasures.begin(), sizeof(sector.header), 0);

    // a corrected codeword of one code unlocks codewords of the other code, wrong corrections can alternate so the passes are limited
    std::array<uint16_t, ECC_CODEWORD_SIZE_MAX> offsets_buffer;
    bool changed = true;
    for(uint32_t pass = 0; changed && pass < ECC_P.count + ECC_Q.count; ++pass)
    {
        changed = false;
        for(auto code : ECC_CODES)
            for(uint32_t i = 0; i < code->count; ++i)
                if(ecc_correct_codeword(block, erasures, ecc_codeword_offsets(offsets_buffer, *code, i)))
                    changed = true;
    }

    bool valid = ecc_block_valid(block);
    if(valid)
        ecc_block_store(sector, block, zero_address);

    return valid;
}

}
