cmake_minimum_required(VERSION 3.28)

# project / version
set(REDUMPER_PROJECT_NAME "redumper" CACHE STRING "Project name")
set(REDUMPER_VERSION_BUILD "LOCAL" CACHE STRING "Build number")
project(${REDUMPER_PROJECT_NAME} LANGUAGES CXX)

# build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Choose the build type" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release" "RelWithDebInfo" "MinSizeRel")
endif()
set(CMAKE_CONFIGURATION_TYPES ${CMAKE_BUILD_TYPE} CACHE INTERNAL "Active configuration" FORCE)

# target operating system, it's assumed that it's the same as the host operating system
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(REDUMPER_TARGET_LINUX 1)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    set(REDUMPER_TARGET_WINDOWS 1)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(REDUMPER_TARGET_MACOS 1)
endif()

# packaging
set(CPACK_GENERATOR "ZIP")
# extract platform suffix from toolchain filename
if(CMAKE_TOOLCHAIN_FILE)
    get_filename_component(toolchain_basename ${CMAKE_TOOLCHAIN_FILE} NAME_WE)
    set(CPACK_PACKAGE_FILE_NAME "${CMAKE_PROJECT_NAME}-${REDUMPER_VERSION_BUILD}-${toolchain_basename}")
else()
    set(CPACK_PACKAGE_FILE_NAME "${CMAKE_PROJECT_NAME}-${REDUMPER_VERSION_BUILD}")
endif()
include(CPack)

# C/C++
set(CMAKE_CXX_STANDARD 20)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    option(REDUMPER_CLANG_USE_LIBCPP "Link to libc++ instead of system default" OFF)

    if(REDUMPER_CLANG_USE_LIBCPP)
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-stdlib=libc++>)
        add_link_options(-stdlib=libc++)
    endif()

    add_link_options(${REDUMPER_CLANG_LINK_OPTIONS})
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
    add_compile_options(-Wall -Wextra -Werror)

    # remove after https://gcc.gnu.org/bugzilla/show_bug.cgi?id=99426 is fixed
    add_compile_options(--param=ggc-min-expand=10000)
elseif(MSVC)
    # build MT configuration by default
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

    # multithreaded build
    add_compile_options(/MP)

    add_definitions(-D_CRT_SECURE_NO_WARNINGS -DNOMINMAX -D_NTSCSI_USER_MODE_)

    set_property(GLOBAL PROPERTY USE_FOLDERS ON)
    # flatten source lists
    file(GLOB_RECURSE files LIST_DIRECTORIES false RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} *)
    foreach(i IN LISTS files)
        get_filename_component(source_path "${i}" PATH)
        string(REPLACE "/" "\\" source_path "${source_path}")
        source_group("${source_path}" FILES ${i})
    endforeach()
endif()

# code formatting
find_program(CLANG_FORMAT "clang-format")

if(CLANG_FORMAT)
    file(GLOB_RECURSE ALL_SOURCE_FILES
        "${PROJECT_SOURCE_DIR}/*.cc"
        "${PROJECT_SOURCE_DIR}/*.hh"
        "${PROJECT_SOURCE_DIR}/*.ixx"
    )
    
    add_custom_target(format COMMAND ${CLANG_FORMAT} -i ${ALL_SOURCE_FILES})
    add_custom_target(check-format COMMAND ${CLANG_FORMAT} --dry-run --Werror ${ALL_SOURCE_FILES})
else()
    message(WARNING "clang-format not found, source code formatting targets will not be available")
endif()

# enable compile_commands.json so clang-tidy can pick up per-TU flags (ignored by MSVC generator)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(redumper)
target_sources(redumper
    PUBLIC
    "dvd/css/css_tables.cc"
    "main.cc"
    "systems/system.hh"
    "utils/throw_line.hh"
    "redumper.manifest"
    PRIVATE FILE_SET cxx_modules TYPE CXX_MODULES FILES
    "cd/cd.ixx"
    "cd/cd_common.ixx"
    "cd/cd_dump_extra.ixx"
    "cd/cd_dump.ixx"
    "cd/spiral/cd_spiral_dump.ixx"
    "cd/spiral/cd_spiral_dreamcast.ixx"
    "cd/spiral/cd_spiral_faketoc.ixx"
    "cd/spiral/cd_spiral_refine.ixx"
    "cd/spiral/cd_spiral_tages.ixx"
    "cd/cdrom.ixx"
    "cd/dreamcast.ixx"
    "cd/cd_ecc.ixx"
    "cd/cd_edc.ixx"
    "cd/fix_msf.ixx"
    "cd/offset_manager.ixx"
    "cd/pid.ixx"
    "cd/protection.ixx"
    "cd/cd_repair.ixx"
    "cd/cd_scrambler.ixx"
    "cd/cd_split.ixx"
    "cd/subcode.ixx"
    "cd/toc.ixx"
    "crc/crc.ixx"
    "crc/crc16_gsm.ixx"
    "crc/crc32.ixx"
    "drive/detect.ixx"
    "drive/flash_mt1959.ixx"
    "drive/flash_plextor.ixx"
    "drive/flash_sd616.ixx"
    "drive/flash_tsst.ixx"
    "drive/plextor.ixx"
    "drive/mediatek.ixx"
    "drive/test.ixx"
    "dvd/aacs.ixx"
    "dvd/bd.ixx"
    "dvd/bd_key.ixx"
    "dvd/bd_scrambler.ixx"
    "dvd/css/css.ixx"
    "dvd/dvd.ixx"
    "dvd/dvd_dump.ixx"
    "dvd/dvd_edc.ixx"
    "dvd/dvd_key.ixx"
    "dvd/dvd_scrambler.ixx"
    "dvd/dvd_split.ixx"
    "dvd/nintendo.ixx"
    "dvd/xbox.ixx"
    "filesystem/apm/apm.ixx"
    "filesystem/apm/apm_browser.ixx"
    "filesystem/apm/apm_defs.ixx"
    "filesystem/hfs/hfs.ixx"
    "filesystem/hfs/hfs_defs.ixx"
    "filesystem/high_sierra/high_sierra.ixx"
    "filesystem/high_sierra/high_sierra_browser.ixx"
    "filesystem/high_sierra/high_sierra_defs.ixx"
    "filesystem/iso9660/iso9660.ixx"
    "filesystem/iso9660/iso9660_browser.ixx"
    "filesystem/iso9660/iso9660_defs.ixx"
    "filesystem/iso9660/iso9660_entry.ixx"
    "filesystem/iso9660/iso9660_map.ixx"
    "filesystem/udf/udf.ixx"
    "filesystem/udf/udf_browser.ixx"
    "filesystem/udf/udf_defs.ixx"
    "filesystem/udf/udf_entry.ixx"
    "filesystem/udf/udf_map.ixx"
    "filesystem/udf/udf_size.ixx"
    "hash/block_hasher.ixx"
    "hash/aes128.ixx"
    "hash/cmac.ixx"
    "hash/edcsa.ixx"
    "hash/md5.ixx"
    "hash/sha1.ixx"
    "readers/disc_read_cdda_reader.ixx"
    "readers/disc_read_reader.ixx"
    "readers/emulated_sector_reader.ixx"
    "readers/image_bin_reader.ixx"
    "readers/image_iso_reader.ixx"
    "readers/image_raw_reader.ixx"
    "readers/image_disk_reader.ixx"
    "readers/image_scram_reader.ixx"
    "readers/image_simple_reader.ixx"
    "readers/data_reader.ixx"
    "scsi/cmd.ixx"
    "scsi/mmc.ixx"
    "scsi/sptd.ixx"
    "systems/securom.ixx"
    "systems/s_cdrom.ixx"
    "systems/s_high_sierra.ixx"
    "systems/s_iso.ixx"
    "systems/dc.ixx"
    "systems/mcd.ixx"
    "systems/psx.ixx"
    "systems/ps2.ixx"
    "systems/ps3.ixx"
    "systems/ps4.ixx"
    "systems/ps5.ixx"
    "systems/sat.ixx"
    "systems/s_xbox.ixx"
    "systems/s_hfs.ixx"
    "systems/gc.ixx"
    "systems/wii.ixx"
    "systems/systems.ixx"
    "utils/animation.ixx"
    "utils/endian.ixx"
    "utils/file_io.ixx"
    "utils/galois.ixx"
    "utils/hex_bin.ixx"
    "utils/logger.ixx"
    "utils/misc.ixx"
    "utils/signal.ixx"
    "utils/strings.ixx"
    "utils/unique_resource.ixx"
	"utils/win32.ixx"
    "common.ixx"
    "debug.ixx"
    "drive.ixx"
    "hash.ixx"
    "info.ixx"
    "interval_set.ixx"
    "offsets.ixx"
    "options.ixx"
    "range.ixx"
    "redumper.ixx"
    "rings.ixx"
    "rom_entry.ixx"
    "skeleton.ixx"
    "version.ixx"
)

target_compile_definitions(redumper PRIVATE REDUMPER_VERSION_BUILD="${REDUMPER_VERSION_BUILD}")

target_include_directories(redumper
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}
    "utils"
)

set(libs
)

if(REDUMPER_TARGET_MACOS)

    find_library(CORE_FOUNDATION CoreFoundation REQUIRED)
    find_library(IO_KIT IOKit REQUIRED)
    find_library(DISK_ARBITRATION DiskArbitration REQUIRED)
    set(libs ${libs}
        ${CORE_FOUNDATION}
        ${IO_KIT}
        ${DISK_ARBITRATION}
    )
endif()

target_link_libraries(redumper ${libs})

if(REDUMPER_TARGET_LINUX)
    set(REDUMPER_LINKER_FLAGS "-static" CACHE STRING "Linker flags")
    target_link_options(redumper PRIVATE "${REDUMPER_LINKER_FLAGS}")
endif()

install(TARGETS redumper DESTINATION "bin")

# bundle LLVM libc++ for C++20 support (system libc++ is too old, static linking not allowed on macOS)
# LLVM_LIB_PATH is set by the macOS toolchain files, builds without them use the libc++ they link to
if(REDUMPER_TARGET_MACOS AND LLVM_LIB_PATH)
    set_target_properties(redumper PROPERTIES INSTALL_RPATH "@executable_path/../lib")
    
    install(FILES
        "${LLVM_LIB_PATH}/c++/libc++.1.0.dylib"
        "${LLVM_LIB_PATH}/c++/libc++.1.dylib"
        "${LLVM_LIB_PATH}/c++/libc++abi.1.0.dylib"
        "${LLVM_LIB_PATH}/c++/libc++abi.1.dylib"
        "${LLVM_LIB_PATH}/libunwind.1.0.dylib"
        "${LLVM_LIB_PATH}/libunwind.1.dylib"
        DESTINATION "lib"
    )
    
    # fix install names after files are copied & re-sign binaries after modification (install_name_tool invalidates signatures)
    install(CODE "
        execute_process(COMMAND install_name_tool -change ${LLVM_LIB_PATH}/c++/libc++.1.dylib @rpath/libc++.1.dylib \${CMAKE_INSTALL_PREFIX}/bin/redumper)
        execute_process(COMMAND install_name_tool -id @rpath/libc++.1.dylib \${CMAKE_INSTALL_PREFIX}/lib/libc++.1.0.dylib)
        execute_process(COMMAND install_name_tool -id @rpath/libc++abi.1.dylib \${CMAKE_INSTALL_PREFIX}/lib/libc++abi.1.0.dylib)
        execute_process(COMMAND install_name_tool -id @rpath/libunwind.1.dylib \${CMAKE_INSTALL_PREFIX}/lib/libunwind.1.0.dylib)
        execute_process(COMMAND codesign --force --sign - \${CMAKE_INSTALL_PREFIX}/bin/redumper)
        execute_process(COMMAND codesign --force --sign - \${CMAKE_INSTALL_PREFIX}/lib/libc++.1.0.dylib)
        execute_process(COMMAND codesign --force --sign - \${CMAKE_INSTALL_PREFIX}/lib/libc++abi.1.0.dylib)
        execute_process(COMMAND codesign --force --sign - \${CMAKE_INSTALL_PREFIX}/lib/libunwind.1.0.dylib)
    ")
endif()

# Windows 7 requires administrative access in order to access the disc drive
if(MSVC AND CMAKE_SYSTEM_VERSION VERSION_EQUAL "6.1")
    set_target_properties(redumper PROPERTIES LINK_FLAGS "/MANIFESTUAC:\"level='requireAdministrator' uiAccess='false'\"")
endif()

enable_testing()

add_subdirectory("tests")

# static analysis (clang-tidy)
find_program(CLANG_TIDY NAMES clang-tidy clang-tidy-18)
find_program(RUN_CLANG_TIDY NAMES run-clang-tidy run-clang-tidy-18 run-clang-tidy.py)

if(CLANG_TIDY AND CMAKE_EXPORT_COMPILE_COMMANDS)
    # only exclude vendored sources pulled in by FetchContent (googletest)
    set(TIDY_FILE_FILTER "^(?!.*/(BUILD|build.*|_deps|tests/gtest/_deps)/).*\\.(cc|ixx)$")

    # collect every project target so all module BMIs are built before clang-tidy runs;
    # otherwise per-TU compile commands fail with "module file not found" / missing modmap files
    get_property(_tidy_root_targets   DIRECTORY .                PROPERTY BUILDSYSTEM_TARGETS)
    get_property(_tidy_gtest_targets  DIRECTORY tests/gtest      PROPERTY BUILDSYSTEM_TARGETS)
    set(_tidy_deps redumper)
    foreach(_t IN LISTS _tidy_root_targets _tidy_gtest_targets)
        if(TARGET ${_t})
            get_target_property(_type ${_t} TYPE)
            if(_type STREQUAL "EXECUTABLE" OR _type STREQUAL "STATIC_LIBRARY" OR _type STREQUAL "SHARED_LIBRARY" OR _type STREQUAL "MODULE_LIBRARY" OR _type STREQUAL "OBJECT_LIBRARY")
                list(APPEND _tidy_deps ${_t})
            endif()
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _tidy_deps)

    if(RUN_CLANG_TIDY)
        add_custom_target(tidy
            COMMAND ${RUN_CLANG_TIDY} -p ${CMAKE_BINARY_DIR}
                                      -clang-tidy-binary ${CLANG_TIDY}
                                      -quiet
                                      "${TIDY_FILE_FILTER}"
            WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
            COMMENT "Running clang-tidy (report only)"
            VERBATIM)
        add_custom_target(tidy-fix
            COMMAND ${RUN_CLANG_TIDY} -p ${CMAKE_BINARY_DIR}
                                      -clang-tidy-binary ${CLANG_TIDY}
                                      -fix -format
                                      "${TIDY_FILE_FILTER}"
            WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
            COMMENT "Running clang-tidy with --fix"
            VERBATIM)
    else()
        message(STATUS "run-clang-tidy not found, falling back to single-process clang-tidy targets")
        # fallback: invoke clang-tidy directly per-file via compile_commands.json
        # (slower; install run-clang-tidy for parallelism)
        add_custom_target(tidy
            COMMAND ${CMAKE_COMMAND} -E echo "Run: clang-tidy -p ${CMAKE_BINARY_DIR} <file> for any source listed in compile_commands.json")
    endif()

    add_dependencies(tidy ${_tidy_deps})
    if(TARGET tidy-fix)
        add_dependencies(tidy-fix ${_tidy_deps})
    endif()
else()
    if(NOT CLANG_TIDY)
        message(STATUS "clang-tidy not found, static analysis targets will not be available")
    endif()
endif()
