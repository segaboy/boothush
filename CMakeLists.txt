cmake_minimum_required(VERSION 3.21)
project(BootHush LANGUAGES C CXX)

if(NOT WIN32)
    message(FATAL_ERROR "Use make -f Makefile.linux on Linux. This CMake build targets Windows.")
endif()

add_library(moira STATIC
    third_party/moira/Moira.cpp
    third_party/moira/MoiraCore68000.cpp
    third_party/moira/MoiraCore68010.cpp
    third_party/moira/MoiraCore68020.cpp
    third_party/moira/MoiraDebugger.cpp
)
target_include_directories(moira SYSTEM PUBLIC third_party/moira)
target_compile_features(moira PUBLIC cxx_std_20)

add_library(i286 STATIC
    third_party/mame-i286/i286.cpp
    third_party/mame-i286/i86.cpp
)
target_include_directories(i286 SYSTEM PUBLIC third_party/mame-i286)
target_compile_features(i286 PUBLIC cxx_std_20)

add_library(boothush_devices STATIC
    src/ega.cpp
    src/iwm.cpp
    src/mac_keyboard.cpp
    src/mac_mouse.cpp
    src/mac_mouse_trace.cpp
    src/mac_rtc.cpp
    src/pc_at_devices.cpp
    src/pcat_floppy.cpp
    src/pcat_hard_disk.cpp
    src/pcat_keyboard.cpp
)
target_include_directories(boothush_devices PUBLIC src)
target_compile_features(boothush_devices PUBLIC cxx_std_20)

add_library(boothush_mac STATIC src/mac128k.cpp src/mac_live_window.cpp)
target_link_libraries(boothush_mac PUBLIC moira boothush_devices user32 gdi32)

add_library(boothush_x64_media STATIC src/x64_media.cpp src/x64_pe_loader.cpp src/x64_soft_probe.cpp)
target_include_directories(boothush_x64_media PUBLIC src)
target_compile_features(boothush_x64_media PUBLIC cxx_std_20)
target_link_libraries(boothush_x64_media PUBLIC bcrypt)

add_library(boothush_x64_firmware_model STATIC src/x64_boot_services.cpp src/x64_efi_memory.cpp src/x64_efi_guest.cpp)
target_include_directories(boothush_x64_firmware_model PUBLIC src)
target_compile_features(boothush_x64_firmware_model PUBLIC cxx_std_20)

add_library(boothush_nes_core STATIC src/nes.cpp)
target_include_directories(boothush_nes_core PUBLIC src)
target_compile_features(boothush_nes_core PUBLIC cxx_std_20)

find_package(Threads REQUIRED)
add_library(boothush_board STATIC src/board_resolver.cpp src/board_machine.cpp src/custom_board.cpp)
target_include_directories(boothush_board PUBLIC src include)
target_compile_features(boothush_board PUBLIC cxx_std_20)
target_link_libraries(boothush_board PUBLIC moira user32 gdi32 winmm Threads::Threads)
add_library(boothush_nes SHARED src/nes_api.cpp)
add_library(BootHush::nes ALIAS boothush_nes)
set_target_properties(boothush_nes PROPERTIES EXPORT_NAME nes PREFIX "")
target_compile_definitions(boothush_nes PRIVATE BOOTHUSH_NES_BUILD)
target_include_directories(boothush_nes PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_link_libraries(boothush_nes PRIVATE boothush_nes_core)
if(MINGW)
    target_link_options(boothush_nes PRIVATE -static -static-libgcc -static-libstdc++)
endif()
include(CMakePackageConfigHelpers)
add_library(boothush_board_api SHARED src/custom_board.cpp)
add_library(BootHush::board ALIAS boothush_board_api)
set_target_properties(boothush_board_api PROPERTIES EXPORT_NAME board PREFIX "" OUTPUT_NAME boothush_board
    ARCHIVE_OUTPUT_NAME boothush_board_import)
target_compile_definitions(boothush_board_api PRIVATE BOOTHUSH_BOARD_BUILD INTERFACE BOOTHUSH_BOARD_SHARED)
target_include_directories(boothush_board_api PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_link_libraries(boothush_board_api PRIVATE boothush_board)
if(MINGW)
    target_link_options(boothush_board_api PRIVATE -static -static-libgcc -static-libstdc++)
endif()
configure_package_config_file(cmake/BootHushBoardConfig.cmake.in "${CMAKE_CURRENT_BINARY_DIR}/BootHushBoardConfig.cmake" INSTALL_DESTINATION lib/cmake/BootHushBoard)
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/BootHushBoardConfigVersion.cmake" VERSION 1.0.0 COMPATIBILITY SameMajorVersion)
install(TARGETS boothush_board_api EXPORT BootHushBoardTargets RUNTIME DESTINATION bin LIBRARY DESTINATION lib ARCHIVE DESTINATION lib)
install(FILES include/boothush/board.h DESTINATION include/boothush)
install(EXPORT BootHushBoardTargets NAMESPACE BootHush:: DESTINATION lib/cmake/BootHushBoard)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/BootHushBoardConfig.cmake" "${CMAKE_CURRENT_BINARY_DIR}/BootHushBoardConfigVersion.cmake" DESTINATION lib/cmake/BootHushBoard)
install(FILES docs/boothush.machine.v1.schema.json sdk/boothush.py sdk/cartridge.py
    sdk/_bhc_archive.py sdk/port.py sdk/project.py docs/project.schema.json DESTINATION share/boothush)
install(FILES boards/idea0002-full-v18.lock.json boards/idea0002-full-v17.lock.json boards/all-chips.bhm boards/atari-dreamcast.bhm
    boards/nes-genesis.bhm boards/mips-16bit.bhm boards/idea0002-full-v19.lock.json boards/all-chips-v19.bhm
    boards/idea0002-full-v20.lock.json boards/all-chips-v20.bhm
    boards/idea0002-full-v21.lock.json boards/all-chips-v21.bhm
    boards/idea0002-full-v22.lock.json boards/all-chips-v22.bhm
    DESTINATION share/boothush/boards)
install(FILES boards/raster-v18/idea0002-full-v18.lock.json boards/raster-v18/all-chips-v18.bhm
    DESTINATION share/boothush/boards/raster-v18)
configure_package_config_file(cmake/BootHushNESConfig.cmake.in "${CMAKE_CURRENT_BINARY_DIR}/BootHushNESConfig.cmake" INSTALL_DESTINATION lib/cmake/BootHushNES)
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/BootHushNESConfigVersion.cmake" VERSION 0.1.1 COMPATIBILITY SameMinorVersion)
install(TARGETS boothush_nes EXPORT BootHushNESTargets RUNTIME DESTINATION bin LIBRARY DESTINATION lib ARCHIVE DESTINATION lib)
install(FILES include/boothush/nes.h DESTINATION include/boothush)
install(EXPORT BootHushNESTargets NAMESPACE BootHush:: DESTINATION lib/cmake/BootHushNES)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/BootHushNESConfig.cmake" "${CMAKE_CURRENT_BINARY_DIR}/BootHushNESConfigVersion.cmake" DESTINATION lib/cmake/BootHushNES)

add_executable(boothush src/main.c src/pc286.cpp src/video_capture.c src/media_convert.c)
install(TARGETS boothush RUNTIME DESTINATION bin)
target_compile_features(boothush PRIVATE c_std_11 cxx_std_20)
target_link_libraries(boothush PRIVATE boothush_mac i286 boothush_x64_media boothush_nes_core boothush_board)

if(MSVC)
    target_compile_options(moira PRIVATE /bigobj)
    target_compile_options(boothush_mac PRIVATE /W4)
    target_compile_options(boothush_board PRIVATE /W4)
    target_compile_options(boothush PRIVATE /W4)
elseif(MINGW)
    target_compile_options(boothush_devices PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(boothush_mac PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(boothush_board PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(boothush PRIVATE -Wall -Wextra -Wpedantic)
    target_link_options(boothush PRIVATE -municode -static)
endif()

include(CTest)
option(BOOTHUSH_GUEST_ONLY "Exclude the external NES core and host-side Quake reference programs from tests" OFF)
option(BOOTHUSH_TEST_MUSIC_LOOP "Exercise a full Sluice loop in BootHush with a generated WAD" OFF)
if(BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_executable(boothush_board_api_test tests/board_api.c)
    target_link_libraries(boothush_board_api_test PRIVATE BootHush::board)
    add_test(NAME board_public_api COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/board_api_fixture.py" "$<TARGET_FILE:boothush_board_api_test>")
    set_tests_properties(board_public_api PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
    add_test(NAME board_fast_validation COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/board_fast_validation.py" "$<TARGET_FILE:boothush>")
    set_tests_properties(board_fast_validation PROPERTIES TIMEOUT 90)
    add_test(NAME board_present COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_board_present.py" "$<TARGET_FILE:boothush>")
    set_tests_properties(board_present PROPERTIES TIMEOUT 45)
    add_test(NAME machine_audio COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_machine_audio.py")
    set_tests_properties(machine_audio PROPERTIES TIMEOUT 90 ENVIRONMENT "BOOTHUSH_EXE=$<TARGET_FILE:boothush>")
    add_test(NAME machine_raster COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_raster_board.py")
    set_tests_properties(machine_raster PROPERTIES TIMEOUT 90 ENVIRONMENT "BOOTHUSH_EXE=$<TARGET_FILE:boothush>")
    add_test(NAME machine_aux COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_aux_board.py")
    add_test(NAME machine_media COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_media_drive.py")
    add_test(NAME machine_aica COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_aica.py")
    add_test(NAME machine_mdec COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_mdec.py")
    add_test(NAME machine_play_axes COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_play_axes.py")
    add_test(NAME machine_play_pad COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_play_pad.py")
    add_test(NAME machine_single_steps COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_single_steps.py")
    set_tests_properties(machine_media machine_aica machine_mdec machine_play_axes machine_play_pad machine_single_steps
        PROPERTIES TIMEOUT 90
        ENVIRONMENT "BOOTHUSH_EXE=$<TARGET_FILE:boothush>;BOOTHUSH_BOARD_LIBRARY=$<TARGET_FILE:boothush_board_api>")
    set_tests_properties(machine_aux PROPERTIES TIMEOUT 90 ENVIRONMENT "BOOTHUSH_EXE=$<TARGET_FILE:boothush>")
    foreach(suite IN ITEMS examples player sdk validation cartridge dual_video)
        add_test(NAME machine_${suite} COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_machine_${suite}.py" "$<TARGET_FILE:boothush>")
        set_tests_properties(machine_${suite} PROPERTIES TIMEOUT 90)
    endforeach()
    set_tests_properties(machine_player machine_cartridge machine_dual_video PROPERTIES
        ENVIRONMENT "BOOTHUSH_BOARD_LIBRARY=$<TARGET_FILE:boothush_board_api>")
    add_test(NAME machine_bhc COMMAND "${Python3_EXECUTABLE}" -B -m unittest discover -v
        -s "${CMAKE_CURRENT_SOURCE_DIR}/tests" -p "test_bhc_*.py")
    set_tests_properties(machine_bhc PROPERTIES TIMEOUT 90 ENVIRONMENT "BOOTHUSH_EXE=$<TARGET_FILE:boothush>")
    add_test(NAME machine_port COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_port.py" "$<TARGET_FILE:boothush>")
    add_test(NAME machine_desktop COMMAND "${Python3_EXECUTABLE}" -B -m unittest discover -v
        -s "${CMAKE_CURRENT_SOURCE_DIR}/tests" -p "test_desktop_*.py")
    set_tests_properties(machine_port machine_desktop PROPERTIES TIMEOUT 120
        ENVIRONMENT "BOOTHUSH_EXE=$<TARGET_FILE:boothush>;BOOTHUSH_BOARD_LIBRARY=$<TARGET_FILE:boothush_board_api>")
    if(NOT BOOTHUSH_GUEST_ONLY)
        # Independent, test-only reference core. Never selected by the public API or CLI.
        add_library(agnes_reference STATIC third_party/agnes/agnes.c)
        target_include_directories(agnes_reference SYSTEM PUBLIC third_party/agnes)
        add_executable(boothush_nes_reference_test tests/test_nes_reference.c)
        target_link_libraries(boothush_nes_reference_test PRIVATE agnes_reference BootHush::nes)
        if(MINGW)
            target_link_options(boothush_nes_reference_test PRIVATE -static)
        endif()
        add_test(NAME nes_reference COMMAND boothush_nes_reference_test)
        set_tests_properties(nes_reference PROPERTIES TIMEOUT 30 LABELS host_reference)
    endif()
    add_executable(boothush_mac_live_cli_test src/main.c src/pc286.cpp src/video_capture.c src/media_convert.c tests/mac_live_cli_window.cpp)
    target_compile_features(boothush_mac_live_cli_test PRIVATE c_std_11 cxx_std_20)
    target_compile_definitions(boothush_mac_live_cli_test PRIVATE
        "$<$<COMPILE_LANGUAGE:C>:mac_live_window_create=boothush_test_window_create>")
    target_link_libraries(boothush_mac_live_cli_test PRIVATE boothush_mac i286 boothush_x64_media boothush_nes_core boothush_board)
    if(MINGW)
        target_link_options(boothush_mac_live_cli_test PRIVATE -municode -static)
    endif()
    add_test(NAME boothush COMMAND
        "${CMAKE_COMMAND}" -E env "BOOTHUSH_EXE=$<TARGET_FILE:boothush>"
        "BOOTHUSH_LIVE_CLI_TEST_EXE=$<TARGET_FILE:boothush_mac_live_cli_test>"
        "BOOTHUSH_TEST_TMP=${CMAKE_CURRENT_BINARY_DIR}"
        "${Python3_EXECUTABLE}" -B -m unittest discover -v -s "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    )
    set_tests_properties(boothush PROPERTIES TIMEOUT 300)
    if(BOOTHUSH_GUEST_ONLY)
        # The unmodified WAD test auto-detects a host helper beside the real CLI.
        # Reject an old helper left behind by reconfiguring a default build.
        add_test(NAME guest_only_preflight COMMAND "${Python3_EXECUTABLE}" -B -c
            [=[import pathlib, sys
cli = pathlib.Path(sys.argv[1]).resolve(strict=True)
if cli.with_name('boothush_quake_wad_loader_test.exe').is_file():
    sys.exit('Host WAD helper found beside BootHush. Use a fresh BOOTHUSH_GUEST_ONLY build directory.')
]=] "$<TARGET_FILE:boothush>")
        set_tests_properties(guest_only_preflight PROPERTIES TIMEOUT 15 FIXTURES_SETUP guest_only)
        set_tests_properties(boothush PROPERTIES FIXTURES_REQUIRED guest_only)
    endif()
    add_executable(boothush_arm_transfer_test tests/test_arm_transfer.cpp)
    target_compile_features(boothush_arm_transfer_test PRIVATE cxx_std_20)
    target_include_directories(boothush_arm_transfer_test PRIVATE src)
    if(MINGW)
        target_link_options(boothush_arm_transfer_test PRIVATE -static)
    endif()
    add_test(NAME board_arm_transfers COMMAND boothush_arm_transfer_test)
    add_executable(boothush_gte_test tests/test_ps1_gte.cpp)
    target_compile_features(boothush_gte_test PRIVATE cxx_std_20)
    target_include_directories(boothush_gte_test PRIVATE src)
    if(MINGW)
        target_link_options(boothush_gte_test PRIVATE -static)
    endif()
    add_test(NAME board_gte COMMAND boothush_gte_test)
    add_executable(boothush_jag_gpu_test tests/test_jag_gpu.cpp)
    target_compile_features(boothush_jag_gpu_test PRIVATE cxx_std_20)
    target_include_directories(boothush_jag_gpu_test PRIVATE src)
    if(MINGW)
        target_link_options(boothush_jag_gpu_test PRIVATE -static)
    endif()
    add_test(NAME board_jag_gpu COMMAND boothush_jag_gpu_test)
    add_executable(boothush_32x_vdp_test tests/test_32x_vdp.cpp)
    target_compile_features(boothush_32x_vdp_test PRIVATE cxx_std_20)
    target_include_directories(boothush_32x_vdp_test PRIVATE src)
    if(MINGW)
        target_link_options(boothush_32x_vdp_test PRIVATE -static)
    endif()
    add_test(NAME board_32x_vdp COMMAND boothush_32x_vdp_test)
    add_executable(boothush_vdp1_test tests/test_vdp1.cpp)
    target_compile_features(boothush_vdp1_test PRIVATE cxx_std_20)
    target_include_directories(boothush_vdp1_test PRIVATE src)
    if(MINGW)
        target_link_options(boothush_vdp1_test PRIVATE -static)
    endif()
    add_test(NAME board_vdp1 COMMAND boothush_vdp1_test)
    add_executable(boothush_pvr_tiles_test tests/test_pvr_tiles.cpp)
    target_compile_features(boothush_pvr_tiles_test PRIVATE cxx_std_20)
    target_include_directories(boothush_pvr_tiles_test PRIVATE src)
    if(MINGW)
        target_link_options(boothush_pvr_tiles_test PRIVATE -static)
    endif()
    add_test(NAME board_pvr_tiles COMMAND boothush_pvr_tiles_test)
    foreach(suite IN ITEMS perf_graphics arm_perf19 arm_local_run aica mdec)
        add_executable(boothush_${suite}_test tests/test_${suite}.cpp)
        target_compile_features(boothush_${suite}_test PRIVATE cxx_std_20)
        target_include_directories(boothush_${suite}_test PRIVATE src)
        if(MINGW)
            target_link_options(boothush_${suite}_test PRIVATE -static)
        endif()
        add_test(NAME board_${suite} COMMAND boothush_${suite}_test)
    endforeach()
    add_executable(boothush_pvr_ta_test tests/test_pvr_ta.cpp)
    target_compile_features(boothush_pvr_ta_test PRIVATE cxx_std_20)
    target_include_directories(boothush_pvr_ta_test PRIVATE src)
    if(MINGW)
        target_link_options(boothush_pvr_ta_test PRIVATE -static)
    endif()
    add_test(NAME board_pvr_ta COMMAND boothush_pvr_ta_test)
    add_executable(boothush_rsp_test tests/test_board_rsp.cpp)
    target_compile_features(boothush_rsp_test PRIVATE cxx_std_20)
    target_include_directories(boothush_rsp_test PRIVATE src)
    if(MINGW)
        target_link_options(boothush_rsp_test PRIVATE -static)
    endif()
    add_test(NAME board_rsp COMMAND boothush_rsp_test)
    add_executable(boothush_pce_test tests/test_pce_video.cpp)
    target_compile_features(boothush_pce_test PRIVATE cxx_std_20)
    target_include_directories(boothush_pce_test PRIVATE src)
    if(MINGW)
        target_link_options(boothush_pce_test PRIVATE -static)
    endif()
    add_test(NAME pce_video COMMAND boothush_pce_test)
    add_executable(boothush_board_raster_test tests/board_raster_test.cpp)
    target_compile_features(boothush_board_raster_test PRIVATE cxx_std_20)
    target_include_directories(boothush_board_raster_test PRIVATE src)
    if(MINGW)
        target_link_options(boothush_board_raster_test PRIVATE -static)
    endif()
    add_test(NAME board_raster COMMAND boothush_board_raster_test)
    add_executable(boothush_board_activity_test tests/test_board_activity.cpp)
    target_compile_features(boothush_board_activity_test PRIVATE cxx_std_20)
    target_include_directories(boothush_board_activity_test PRIVATE src)
    if(MINGW)
        target_link_options(boothush_board_activity_test PRIVATE -static)
    endif()
    add_test(NAME board_activity COMMAND boothush_board_activity_test)
    add_executable(boothush_board_scheduler_test tests/test_board_scheduler.cpp)
    target_compile_features(boothush_board_scheduler_test PRIVATE cxx_std_20)
    target_include_directories(boothush_board_scheduler_test PRIVATE src)
    if(MINGW)
        target_link_options(boothush_board_scheduler_test PRIVATE -static)
    endif()
    add_test(NAME board_scheduler COMMAND boothush_board_scheduler_test)
    add_executable(boothush_board_window_test tests/board_window_input.cpp src/custom_board.cpp)
    target_compile_definitions(boothush_board_window_test PRIVATE BOOTHUSH_BOARD_WINDOW_TEST)
    target_link_libraries(boothush_board_window_test PRIVATE boothush_board)
    if(MINGW)
        target_compile_options(boothush_board_window_test PRIVATE -Wall -Wextra -Wpedantic)
        target_link_options(boothush_board_window_test PRIVATE -static)
    endif()
    add_test(NAME tideworks_window COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/tideworks_window.py" "$<TARGET_FILE:boothush_board_window_test>")
    add_executable(boothush_board_look_test tests/test_board_look.cpp)
    target_compile_definitions(boothush_board_look_test PRIVATE BOOTHUSH_BOARD_WINDOW_TEST)
    target_link_libraries(boothush_board_look_test PRIVATE boothush_board)
    if(MINGW)
        target_link_options(boothush_board_look_test PRIVATE -static)
    endif()
    add_test(NAME board_look_controls COMMAND boothush_board_look_test)
    add_test(NAME tideworks_3d COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/tideworks_3d.py" "$<TARGET_FILE:boothush>")
    add_test(NAME tideworks_jump COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/tideworks_jump.py" "$<TARGET_FILE:boothush>")
    add_test(NAME tideworks_gpu COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/tideworks_gpu.py" "$<TARGET_FILE:boothush>")
    set_tests_properties(tideworks_gpu PROPERTIES TIMEOUT 90)
    add_test(NAME tideworks_video COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/tideworks_video.py" "$<TARGET_FILE:boothush>")
    set_tests_properties(tideworks_video PROPERTIES TIMEOUT 210 SKIP_RETURN_CODE 77)
    add_test(NAME tideworks_relay COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/tideworks_relay.py" "$<TARGET_FILE:boothush>")
    set_tests_properties(tideworks_relay PROPERTIES TIMEOUT 420 SKIP_RETURN_CODE 77)
    set_tests_properties(tideworks_jump PROPERTIES TIMEOUT 200 SKIP_RETURN_CODE 77)
    set_tests_properties(tideworks_window tideworks_3d PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
    set_tests_properties(tideworks_window PROPERTIES TIMEOUT 210)
    if(BOOTHUSH_GUEST_ONLY)
        set_tests_properties(tideworks_window tideworks_3d tideworks_jump tideworks_gpu tideworks_video
            tideworks_relay PROPERTIES FIXTURES_REQUIRED guest_only)
    endif()
    if(BOOTHUSH_TEST_MUSIC_LOOP)
        add_test(NAME idea0002_music_loop COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/idea0002_music_loop.py" --boothush "$<TARGET_FILE:boothush>")
        set_tests_properties(idea0002_music_loop PROPERTIES TIMEOUT 720 LABELS "idea0002;long")
        if(BOOTHUSH_GUEST_ONLY)
            set_tests_properties(idea0002_music_loop PROPERTIES FIXTURES_REQUIRED guest_only)
        endif()
    endif()

    add_executable(boothush_x64_boot_services_test tests/test_x64_boot_services.cpp)
    target_link_libraries(boothush_x64_boot_services_test PRIVATE boothush_x64_firmware_model)
    if(MINGW)
        target_link_options(boothush_x64_boot_services_test PRIVATE -static)
    endif()
    add_test(NAME x64_boot_services COMMAND boothush_x64_boot_services_test)
    set_tests_properties(x64_boot_services PROPERTIES TIMEOUT 20)

    add_executable(boothush_x64_efi_memory_test tests/test_x64_efi_memory.cpp)
    target_link_libraries(boothush_x64_efi_memory_test PRIVATE boothush_x64_firmware_model boothush_x64_media)
    if(MINGW)
        target_link_options(boothush_x64_efi_memory_test PRIVATE -static)
    endif()
    add_test(NAME x64_efi_memory COMMAND boothush_x64_efi_memory_test)
    set_tests_properties(x64_efi_memory PROPERTIES TIMEOUT 20)

    add_executable(boothush_x64_efi_guest_test tests/test_x64_efi_guest.cpp)
    target_link_libraries(boothush_x64_efi_guest_test PRIVATE boothush_x64_firmware_model)
    if(MINGW)
        target_link_options(boothush_x64_efi_guest_test PRIVATE -static)
    endif()
    add_test(NAME x64_efi_guest COMMAND boothush_x64_efi_guest_test)
    set_tests_properties(x64_efi_guest PROPERTIES TIMEOUT 20)

    add_executable(boothush_x64_pe_loader_test tests/test_x64_pe_loader.cpp)
    target_link_libraries(boothush_x64_pe_loader_test PRIVATE boothush_x64_media)
    if(MINGW)
        target_link_options(boothush_x64_pe_loader_test PRIVATE -static)
    endif()
    add_test(NAME x64_pe_loader COMMAND boothush_x64_pe_loader_test)
    set_tests_properties(x64_pe_loader PROPERTIES TIMEOUT 20)

    add_executable(boothush_x64_soft_probe_test tests/test_x64_soft_probe.cpp)
    target_link_libraries(boothush_x64_soft_probe_test PRIVATE boothush_x64_media)
    if(MINGW)
        target_link_options(boothush_x64_soft_probe_test PRIVATE -static)
    endif()
    add_test(NAME x64_soft_probe COMMAND boothush_x64_soft_probe_test)
    set_tests_properties(x64_soft_probe PROPERTIES TIMEOUT 20)

    add_executable(boothush_nes_cpu_test tests/test_nes_cpu.cpp)
    if(MINGW)
        target_link_options(boothush_nes_cpu_test PRIVATE -static)
    endif()
    add_test(NAME nes_cpu COMMAND boothush_nes_cpu_test)
    set_tests_properties(nes_cpu PROPERTIES TIMEOUT 20)

    add_executable(boothush_nes_api_test tests/test_nes_public_api.c)
    target_link_libraries(boothush_nes_api_test PRIVATE BootHush::nes)
    if(MINGW)
        target_link_options(boothush_nes_api_test PRIVATE -static)
    endif()
    add_test(NAME nes_public_api COMMAND boothush_nes_api_test)
    set_tests_properties(nes_public_api PROPERTIES TIMEOUT 30)

    if(NOT BOOTHUSH_GUEST_ONLY)
        add_executable(boothush_quake_pvs_reference_test
            ports/quake-idea0002/pvs_worker.c
            ports/quake-idea0002/pvs_reference_test.c)
        target_compile_features(boothush_quake_pvs_reference_test PRIVATE c_std_11)
        if(MINGW)
            target_compile_options(boothush_quake_pvs_reference_test PRIVATE -Wall -Wextra -Wpedantic)
            target_link_options(boothush_quake_pvs_reference_test PRIVATE -static)
        endif()
        add_test(NAME quake_pvs_reference COMMAND boothush_quake_pvs_reference_test)

        add_executable(boothush_quake_wad_loader_test
            ports/quake-idea0002/wad_loader.c
            ports/quake-idea0002/wad_loader_test.c)
        target_compile_features(boothush_quake_wad_loader_test PRIVATE c_std_11)
        if(MINGW)
            target_compile_options(boothush_quake_wad_loader_test PRIVATE -Wall -Wextra -Wpedantic)
            target_link_options(boothush_quake_wad_loader_test PRIVATE -static)
        endif()
        add_test(NAME quake_wad_loader COMMAND boothush_quake_wad_loader_test)
        set_tests_properties(quake_pvs_reference quake_wad_loader PROPERTIES TIMEOUT 20 LABELS host_reference)
    endif()

    foreach(device IN ITEMS ega mac_keyboard mac_mouse mac_rtc pc_at_devices pcat_floppy pcat_keyboard pcat_mouse)
        set(test_target "boothush_${device}_test")
        add_executable("${test_target}" "tests/test_${device}.cpp")
        target_link_libraries("${test_target}" PRIVATE boothush_devices)
        if(MINGW)
            target_link_options("${test_target}" PRIVATE -static)
        endif()
        add_test(NAME "${device}" COMMAND "${test_target}")
        set_tests_properties("${device}" PROPERTIES TIMEOUT 20)
    endforeach()

    add_executable(boothush_mac_live_test tests/test_mac_live.cpp)
    target_link_libraries(boothush_mac_live_test PRIVATE boothush_mac bcrypt)
    if(MINGW)
        target_link_options(boothush_mac_live_test PRIVATE -static)
    endif()
    add_test(NAME mac_live COMMAND boothush_mac_live_test)
    set_tests_properties(mac_live PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

    add_executable(boothush_live_keyboard_test tests/test_live_keyboard.cpp)
    add_executable(boothush_mac_live_relative_test tests/test_mac_live_relative.cpp)
    add_executable(boothush_mac_live_capture_setup_test tests/test_mac_live_capture_setup.cpp)
    target_include_directories(boothush_mac_live_capture_setup_test PRIVATE src)
    target_compile_features(boothush_mac_live_capture_setup_test PRIVATE cxx_std_20)
    target_link_libraries(boothush_mac_live_capture_setup_test PRIVATE user32 gdi32)
    target_link_libraries(boothush_mac_live_relative_test PRIVATE boothush_mac)
    target_link_libraries(boothush_live_keyboard_test PRIVATE boothush_mac)
    add_executable(boothush_live_keyboard_cli_test src/main.c src/pc286.cpp src/video_capture.c src/media_convert.c tests/live_keyboard_cli_window.cpp)
    target_compile_features(boothush_live_keyboard_cli_test PRIVATE c_std_11 cxx_std_20)
    target_compile_definitions(boothush_live_keyboard_cli_test PRIVATE
        "$<$<COMPILE_LANGUAGE:C>:mac_live_window_create=boothush_key_test_mac_create>"
        "$<$<COMPILE_LANGUAGE:C>:bh_live_window_create=boothush_key_test_create>")
    target_link_libraries(boothush_live_keyboard_cli_test PRIVATE boothush_mac i286 boothush_x64_media boothush_nes_core boothush_board)
    if(MINGW)
        target_link_options(boothush_live_keyboard_test PRIVATE -static)
        target_link_options(boothush_mac_live_relative_test PRIVATE -static)
        target_link_options(boothush_mac_live_capture_setup_test PRIVATE -static)
        target_link_options(boothush_live_keyboard_cli_test PRIVATE -municode -static)
    endif()
    add_test(NAME live_keyboard COMMAND boothush_live_keyboard_test)
    add_test(NAME mac_live_relative COMMAND boothush_mac_live_relative_test)
    add_test(NAME mac_live_capture_setup COMMAND boothush_mac_live_capture_setup_test)
    add_test(NAME live_keyboard_cli COMMAND "${CMAKE_COMMAND}" -E env
        "BOOTHUSH_EXE=$<TARGET_FILE:boothush>"
        "BOOTHUSH_LIVE_KEY_TEST_EXE=$<TARGET_FILE:boothush_live_keyboard_cli_test>"
        "BOOTHUSH_TEST_TMP=${CMAKE_CURRENT_BINARY_DIR}"
        "${Python3_EXECUTABLE}" -B -m unittest discover -v -s "${CMAKE_CURRENT_SOURCE_DIR}/tests" -p test_live_keyboard_cli.py)
    add_test(NAME human_session COMMAND "${CMAKE_COMMAND}" -E env
        "BOOTHUSH_EXE=$<TARGET_FILE:boothush>"
        "BOOTHUSH_LIVE_KEY_TEST_EXE=$<TARGET_FILE:boothush_live_keyboard_cli_test>"
        "BOOTHUSH_TEST_TMP=${CMAKE_CURRENT_BINARY_DIR}"
        "${Python3_EXECUTABLE}" -B -m unittest discover -v -s "${CMAKE_CURRENT_SOURCE_DIR}/tests" -p test_human_session.py)
    set_tests_properties(live_keyboard mac_live_relative mac_live_capture_setup live_keyboard_cli human_session PROPERTIES TIMEOUT 30)
endif()
