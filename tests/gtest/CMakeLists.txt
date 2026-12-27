include(GoogleTest)


# add_gtest(<target> SOURCE <test.cc> MODULES <module1.ixx> [module2.ixx ...] [WORKING_DIRECTORY <dir>])
function(add_gtest target)
    cmake_parse_arguments(ARG "" "SOURCE;WORKING_DIRECTORY" "MODULES" ${ARGN})

    add_executable(${target})
    target_include_directories(${target} PRIVATE ${CMAKE_SOURCE_DIR} "${CMAKE_SOURCE_DIR}/utils")
    target_sources(${target}
        PRIVATE
            ${ARG_SOURCE}
        PRIVATE
        FILE_SET cxx_modules
        TYPE CXX_MODULES
        BASE_DIRS
            "${CMAKE_SOURCE_DIR}"
        FILES
            ${ARG_MODULES}
    )
    target_link_libraries(${target} PRIVATE GTest::gtest_main)

    if(ARG_WORKING_DIRECTORY)
        gtest_discover_tests(${target} WORKING_DIRECTORY "${ARG_WORKING_DIRECTORY}" DISCOVERY_MODE PRE_TEST)
    else()
        gtest_discover_tests(${target} DISCOVERY_MODE PRE_TEST)
    endif()
endfunction()


add_gtest(gtest_interval_set
    SOURCE  "test_interval_set.cc"
    MODULES "${CMAKE_SOURCE_DIR}/interval_set.ixx"
)

add_gtest(gtest_scale
    SOURCE  "test_scale.cc"
    MODULES "${CMAKE_SOURCE_DIR}/utils/misc.ixx"
)

add_gtest(gtest_lbamsf
    SOURCE  "test_lbamsf.cc"
    MODULES
        "${CMAKE_SOURCE_DIR}/cd/cd.ixx"
)

add_gtest(gtest_c2_shift SOURCE "test_c2_shift.cc" MODULES "${CMAKE_SOURCE_DIR}/cd/cd.ixx")

add_gtest(gtest_bcd
    SOURCE  "test_bcd.cc"
    MODULES
        "${CMAKE_SOURCE_DIR}/cd/cd.ixx"
)

add_gtest(gtest_unscramble
    SOURCE  "test_unscramble.cc"
    MODULES
        "${CMAKE_SOURCE_DIR}/cd/cd.ixx"
        "${CMAKE_SOURCE_DIR}/cd/cdrom.ixx"
        "${CMAKE_SOURCE_DIR}/cd/cd_scrambler.ixx"
        "${CMAKE_SOURCE_DIR}/utils/file_io.ixx"
        "${CMAKE_SOURCE_DIR}/utils/misc.ixx"
        "${CMAKE_SOURCE_DIR}/utils/strings.ixx"
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
target_compile_definitions(gtest_unscramble PRIVATE
    REDUMPER_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../unscramble"
)

add_gtest(gtest_bd SOURCE "test_bd.cc" MODULES "${CMAKE_SOURCE_DIR}/cd/cd.ixx" "${CMAKE_SOURCE_DIR}/cd/cdrom.ixx" "${CMAKE_SOURCE_DIR}/crc/crc.ixx" "${CMAKE_SOURCE_DIR}/dvd/bd.ixx"
    "${CMAKE_SOURCE_DIR}/dvd/bd_scrambler.ixx" "${CMAKE_SOURCE_DIR}/dvd/dvd_edc.ixx" "${CMAKE_SOURCE_DIR}/scsi/mmc.ixx" "${CMAKE_SOURCE_DIR}/utils/endian.ixx" "${CMAKE_SOURCE_DIR}/utils/misc.ixx")

add_gtest(gtest_ecc SOURCE "test_ecc.cc" MODULES "${CMAKE_SOURCE_DIR}/cd/cd.ixx" "${CMAKE_SOURCE_DIR}/cd/cdrom.ixx" "${CMAKE_SOURCE_DIR}/cd/cd_ecc.ixx" "${CMAKE_SOURCE_DIR}/cd/cd_edc.ixx"
    "${CMAKE_SOURCE_DIR}/crc/crc.ixx" "${CMAKE_SOURCE_DIR}/utils/galois.ixx" "${CMAKE_SOURCE_DIR}/utils/misc.ixx")

add_gtest(gtest_crc
    SOURCE  "test_crc.cc"
    MODULES
        "${CMAKE_SOURCE_DIR}/cd/cd.ixx"
        "${CMAKE_SOURCE_DIR}/cd/cdrom.ixx"
        "${CMAKE_SOURCE_DIR}/crc/crc.ixx"
        "${CMAKE_SOURCE_DIR}/crc/crc16_gsm.ixx"
        "${CMAKE_SOURCE_DIR}/crc/crc32.ixx"
        "${CMAKE_SOURCE_DIR}/cd/cd_edc.ixx"
        "${CMAKE_SOURCE_DIR}/dvd/dvd_edc.ixx"
        "${CMAKE_SOURCE_DIR}/utils/misc.ixx"
)

add_gtest(gtest_aes_cmac
    SOURCE  "test_aes_cmac.cc"
    MODULES
        "${CMAKE_SOURCE_DIR}/hash/aes128.ixx"
        "${CMAKE_SOURCE_DIR}/hash/cmac.ixx"
)

add_gtest(gtest_range
    SOURCE  "test_range.cc"
    MODULES "${CMAKE_SOURCE_DIR}/range.ixx"
)

add_gtest(gtest_misc
    SOURCE  "test_misc.cc"
    MODULES "${CMAKE_SOURCE_DIR}/utils/misc.ixx"
)

add_gtest(gtest_bit_copy
    SOURCE  "test_bit_copy.cc"
    MODULES "${CMAKE_SOURCE_DIR}/utils/misc.ixx"
)

add_gtest(gtest_file_io SOURCE "test_file_io.cc" MODULES "${CMAKE_SOURCE_DIR}/utils/file_io.ixx")

add_gtest(gtest_udf
    SOURCE  "test_udf.cc"
    MODULES "${CMAKE_SOURCE_DIR}/filesystem/udf/udf_size.ixx"
)

add_gtest(gtest_udf_map SOURCE "test_udf_map.cc" MODULES "${CMAKE_SOURCE_DIR}/cd/cd.ixx" "${CMAKE_SOURCE_DIR}/cd/cdrom.ixx" "${CMAKE_SOURCE_DIR}/filesystem/udf/udf.ixx"
    "${CMAKE_SOURCE_DIR}/filesystem/udf/udf_browser.ixx" "${CMAKE_SOURCE_DIR}/filesystem/udf/udf_defs.ixx" "${CMAKE_SOURCE_DIR}/filesystem/udf/udf_entry.ixx"
    "${CMAKE_SOURCE_DIR}/filesystem/udf/udf_map.ixx" "${CMAKE_SOURCE_DIR}/hash/block_hasher.ixx" "${CMAKE_SOURCE_DIR}/hash/sha1.ixx" "${CMAKE_SOURCE_DIR}/readers/data_reader.ixx"
    "${CMAKE_SOURCE_DIR}/utils/endian.ixx" "${CMAKE_SOURCE_DIR}/utils/hex_bin.ixx" "${CMAKE_SOURCE_DIR}/utils/misc.ixx" "${CMAKE_SOURCE_DIR}/utils/strings.ixx")

add_gtest(gtest_iso9660_map SOURCE "test_iso9660_map.cc" MODULES "${CMAKE_SOURCE_DIR}/cd/cd.ixx" "${CMAKE_SOURCE_DIR}/cd/cdrom.ixx" "${CMAKE_SOURCE_DIR}/filesystem/iso9660/iso9660.ixx"
    "${CMAKE_SOURCE_DIR}/filesystem/iso9660/iso9660_browser.ixx" "${CMAKE_SOURCE_DIR}/filesystem/iso9660/iso9660_defs.ixx" "${CMAKE_SOURCE_DIR}/filesystem/iso9660/iso9660_entry.ixx"
    "${CMAKE_SOURCE_DIR}/filesystem/iso9660/iso9660_map.ixx" "${CMAKE_SOURCE_DIR}/hash/block_hasher.ixx" "${CMAKE_SOURCE_DIR}/hash/sha1.ixx" "${CMAKE_SOURCE_DIR}/readers/data_reader.ixx"
    "${CMAKE_SOURCE_DIR}/utils/endian.ixx" "${CMAKE_SOURCE_DIR}/utils/hex_bin.ixx" "${CMAKE_SOURCE_DIR}/utils/logger.ixx" "${CMAKE_SOURCE_DIR}/utils/misc.ixx" "${CMAKE_SOURCE_DIR}/utils/strings.ixx")
