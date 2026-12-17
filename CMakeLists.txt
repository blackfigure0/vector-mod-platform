cmake_minimum_required(VERSION 3.24)
project(VectorPlatform VERSION 0.1.40 LANGUAGES C CXX)

option(VECTOR_PERSONAL_DEBUG "Enable private companion automation" OFF)
if(VECTOR_PERSONAL_DEBUG)
    add_compile_definitions(VECTOR_PERSONAL_DEBUG)
endif()

include(CTest)
include(CMakePackageConfigHelpers)
include(GNUInstallDirs)

option(VECTOR_BUILD_HOST "Build the Windows x86 adapter and launcher" ${WIN32})
if(VECTOR_BUILD_HOST AND (NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4))
    message(FATAL_ERROR "The runtime host requires Windows x86. Use the windows-x86 preset.")
endif()

add_library(vmod_sdk INTERFACE)
add_library(vmod::sdk ALIAS vmod_sdk)
set_target_properties(vmod_sdk PROPERTIES EXPORT_NAME sdk)
target_include_directories(vmod_sdk INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/sdk/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/json>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(vmod_sdk INTERFACE cxx_std_20)

set(RUNTIME_SOURCES
    runtime/src/runtime.cpp
    runtime/src/runtime_services.cpp
    runtime/src/runtime_menu.cpp
    runtime/src/runtime_actors.cpp
    runtime/src/runtime_input.cpp
    runtime/src/runtime_scene.cpp
    runtime/src/runtime_simulation.cpp
)
add_library(vmod_runtime OBJECT ${RUNTIME_SOURCES} runtime/src/runtime_presentation.cpp)
target_link_libraries(vmod_runtime PUBLIC vmod::sdk)
target_include_directories(vmod_runtime PUBLIC runtime/include)

add_library(vector_adapter OBJECT adapter/src/ipc/frame_channel.cpp)
target_include_directories(vector_adapter PUBLIC adapter/include)
target_compile_features(vector_adapter PUBLIC cxx_std_20)
if(WIN32)
    target_sources(vector_adapter PRIVATE adapter/src/ipc/windows_channel.cpp)
endif()

if(MSVC)
    foreach(target vmod_runtime vector_adapter)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    endforeach()
else()
    foreach(target vmod_runtime vector_adapter)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endforeach()
endif()

if(VECTOR_BUILD_HOST)
    if(MSVC)
        enable_language(ASM_MASM)
        set_source_files_properties(adapter/src/hooks/exception_chain_x86.asm PROPERTIES COMPILE_OPTIONS "/safeseh")
    endif()
    add_library(vector_game STATIC adapter/src/core/game.cpp adapter/src/hooks/call_site.cpp adapter/src/actors/game_pose_memory.cpp)
    target_include_directories(vector_game PUBLIC adapter/include adapter/src)
    target_compile_features(vector_game PUBLIC cxx_std_20)
    add_library(vector_adapter_win OBJECT adapter/src/core/attachment.cpp adapter/src/core/game_build.cpp)
    target_include_directories(vector_adapter_win PUBLIC adapter/include)
    target_compile_features(vector_adapter_win PUBLIC cxx_std_20)
    target_link_libraries(vector_adapter_win PUBLIC bcrypt)
    add_library(vmod_catalog OBJECT runtime/src/catalog.cpp)
    target_link_libraries(vmod_catalog PUBLIC vmod_runtime)
    target_compile_definitions(vmod_catalog PRIVATE
        VMOD_SDK_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
        VMOD_SDK_VERSION_MINOR=${PROJECT_VERSION_MINOR}
        VMOD_SDK_VERSION_PATCH=${PROJECT_VERSION_PATCH})
    target_include_directories(vmod_catalog SYSTEM PUBLIC third_party/json)

    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/miniz_export.h" CONTENT "#define MINIZ_EXPORT\n" @ONLY)
    add_library(vmod_zip OBJECT third_party/miniz/miniz.c third_party/miniz/miniz_zip.c
                third_party/miniz/miniz_tinfl.c third_party/miniz/miniz_tdef.c)
    target_compile_definitions(vmod_zip PUBLIC MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
    target_include_directories(vmod_zip SYSTEM PUBLIC third_party/miniz "${CMAKE_CURRENT_BINARY_DIR}")
    add_library(vmod_packages OBJECT launcher/src/packages.cpp)
    target_include_directories(vmod_packages PUBLIC launcher/src)
    target_link_libraries(vmod_packages PUBLIC vmod_catalog vmod_zip bcrypt)

    set(GAME_MENU_SOURCES
        adapter/src/ui/game_menu.cpp
        adapter/src/ui/menu_edit.cpp
        adapter/src/ui/menu_widgets.cpp
    )
    add_library(vector-adapter SHARED
        adapter/src/actors/game_actor.cpp
        adapter/src/actors/game_remote_actors.cpp
        adapter/src/actors/game_remote_model.cpp
        adapter/src/actors/game_remote_renderer.cpp
        adapter/src/actors/game_wardrobe.cpp
        adapter/src/adapter.cpp
        adapter/src/diagnostics/frame_metrics.cpp
        adapter/src/gameplay/game_camera_view.cpp
        adapter/src/gameplay/game_capture.cpp
        adapter/src/gameplay/game_round.cpp
        adapter/src/gameplay/game_scene.cpp
        adapter/src/gameplay/game_trick_access.cpp
        adapter/src/gameplay/game_tweaks.cpp
        adapter/src/hooks/native_buffer_upload.cpp
        adapter/src/hooks/native_exception_chain.cpp
        adapter/src/hooks/native_music_player.cpp
        adapter/src/hooks/trampolines.cpp
        adapter/src/input/game_aim.cpp
        adapter/src/input/game_input.cpp
        adapter/src/rendering/game_draw.cpp
        adapter/src/rendering/game_gl.cpp
        adapter/src/rendering/game_native_draw.cpp
        adapter/src/rendering/game_phantom_composite.cpp
        adapter/src/rendering/game_png.cpp
        adapter/src/rendering/game_polygon_batch.cpp
        adapter/src/simulation/game_simulation.cpp
        adapter/src/simulation/game_simulation_runners.cpp
        ${GAME_MENU_SOURCES}
        adapter/src/ui/game_population.cpp
        adapter/src/ui/game_startup_loading.cpp
        adapter/src/ui/game_store_prices.cpp
        adapter/src/ui/gameplay_buttons.cpp
        adapter/src/ui/hunter/game_hunter_effects.cpp
        adapter/src/ui/hunter/game_hunter_indicator.cpp
        runtime/src/modules.cpp)
    foreach(icon population update square)
        set(icon_path "${CMAKE_CURRENT_SOURCE_DIR}/adapter/resources/${icon}.png")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${icon_path}")
        file(READ "${icon_path}" icon_hex HEX)
        string(REGEX REPLACE "(..)" "0x\\1,\n" icon_bytes "${icon_hex}")
        file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/vector_${icon}_icon.inc" CONTENT "${icon_bytes}" @ONLY)
    endforeach()
    target_include_directories(vector-adapter PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    foreach(state normal pressed activate)
        set(footer_art "${CMAKE_CURRENT_SOURCE_DIR}/adapter/resources/options-footer-${state}.png")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${footer_art}")
        file(READ "${footer_art}" footer_hex HEX)
        string(REGEX REPLACE "(..)" "0x\\1,\n" footer_bytes "${footer_hex}")
        file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/vector_options_footer_${state}.inc" CONTENT "${footer_bytes}" @ONLY)
    endforeach()
    set_target_properties(vector-adapter PROPERTIES PREFIX "")
    if(MSVC)
        target_sources(vector-adapter PRIVATE adapter/src/hooks/exception_chain_x86.asm)
        option(VECTOR_PARALLEL_ADAPTER_BUILD "Compile the MSVC adapter with four compiler processes" ON)
        if(VECTOR_PARALLEL_ADAPTER_BUILD)
            target_compile_options(vector-adapter PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/MP4>")
        endif()
        target_link_options(vector-adapter PRIVATE /SAFESEH)
    endif()
    target_link_libraries(vector-adapter PRIVATE vector_game vector_adapter vector_adapter_win vmod_catalog vmod_runtime user32 gdi32 comctl32 ole32 strmiids)

    add_executable(vector-launcher launcher/src/main.cpp launcher/src/game_session.cpp)
    set_target_properties(vector-launcher PROPERTIES OUTPUT_NAME vmod)
    target_link_libraries(vector-launcher PRIVATE vector_adapter vector_adapter_win
                         vmod_catalog vmod_zip vmod_packages user32)
    if(MINGW)
        target_link_options(vector-launcher PRIVATE -municode)
    endif()
    install(TARGETS vector-adapter vector-launcher RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES third_party/miniz/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/vmod/licenses)

endif()

install(DIRECTORY sdk/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES third_party/json/LICENSE.MIT DESTINATION ${CMAKE_INSTALL_DATADIR}/vmod/licenses)
install(FILES third_party/json/json.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/vmod RENAME debug_json.hpp)
install(FILES sdk/schema/mod.schema.json sdk/menu-layout.md sdk/abi.md DESTINATION ${CMAKE_INSTALL_DATADIR}/vmod)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/vmod/licenses RENAME VectorPlatform.LICENSE)
install(DIRECTORY templates/minimal DESTINATION ${CMAKE_INSTALL_DATADIR}/vmod/templates)
install(TARGETS vmod_sdk EXPORT vmodTargets)
set(vmod_cmake_directory "${CMAKE_INSTALL_LIBDIR}/cmake/vmod")
install(EXPORT vmodTargets NAMESPACE vmod:: DESTINATION "${vmod_cmake_directory}")
configure_package_config_file(sdk/cmake/vmodConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/vmodConfig.cmake"
    INSTALL_DESTINATION "${vmod_cmake_directory}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/vmodConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion ARCH_INDEPENDENT)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/vmodConfig.cmake"
              "${CMAKE_CURRENT_BINARY_DIR}/vmodConfigVersion.cmake"
        DESTINATION "${vmod_cmake_directory}")

if(BUILD_TESTING)
    add_executable(platform-tests tests/native/runtime/platform_tests.cpp tests/native/runtime/abi_layout.c)
    target_link_libraries(platform-tests PRIVATE vector_adapter vmod_runtime)
    target_compile_features(platform-tests PRIVATE c_std_11)
    target_include_directories(platform-tests PRIVATE adapter/src)
    add_test(NAME platform.runtime_contracts COMMAND platform-tests)
    add_executable(runtime-dispatch-tests tests/native/runtime/runtime_dispatch_tests.cpp)
    target_link_libraries(runtime-dispatch-tests PRIVATE vmod_runtime)
    add_test(NAME platform.runtime_dispatch COMMAND runtime-dispatch-tests)
    add_executable(menu-transition-tests tests/native/ui/menu_transition_tests.cpp)
    target_include_directories(menu-transition-tests PRIVATE adapter/src)
    target_compile_features(menu-transition-tests PRIVATE cxx_std_20)
    add_test(NAME platform.menu_transition COMMAND menu-transition-tests)
    add_executable(round-timing-tests tests/native/gameplay/round_timing_tests.cpp)
    target_include_directories(round-timing-tests PRIVATE adapter/src)
    target_compile_features(round-timing-tests PRIVATE cxx_std_20)
    target_link_libraries(round-timing-tests PRIVATE vmod::sdk)
    add_test(NAME platform.round_policy COMMAND round-timing-tests)
    add_executable(localization-tests tests/native/ui/localization_tests.cpp)
    target_link_libraries(localization-tests PRIVATE vmod::sdk)
    add_test(NAME platform.localization COMMAND localization-tests)
    if(VECTOR_BUILD_HOST)
        add_executable(frame-metrics-tests tests/native/rendering/frame_metrics_tests.cpp adapter/src/diagnostics/frame_metrics.cpp)
        target_include_directories(frame-metrics-tests PRIVATE adapter/src)
        target_compile_features(frame-metrics-tests PRIVATE cxx_std_20)
        add_test(NAME platform.frame_metrics COMMAND frame-metrics-tests)
        add_executable(polygon-batch-tests tests/native/rendering/polygon_batch_tests.cpp adapter/src/rendering/game_polygon_batch.cpp)
        target_include_directories(polygon-batch-tests PRIVATE adapter/src)
        target_link_libraries(polygon-batch-tests PRIVATE vector_adapter vmod::sdk)
        add_test(NAME platform.polygon_batch COMMAND polygon-batch-tests)
        add_executable(debug-session-tests tests/native/runtime/debug_session_tests.cpp)
        target_link_libraries(debug-session-tests PRIVATE vmod::sdk)
        add_test(NAME platform.debug_session COMMAND debug-session-tests)
        add_executable(pose-memory-tests tests/native/rendering/pose_memory_tests.cpp adapter/src/actors/game_pose_memory.cpp)
        target_include_directories(pose-memory-tests PRIVATE adapter/src)
        target_link_libraries(pose-memory-tests PRIVATE vector_adapter)
        add_test(NAME platform.pose_memory COMMAND pose-memory-tests)
        if(MSVC)
            add_executable(native-exception-chain-tests tests/native/hooks/native_exception_chain_tests.cpp
                           adapter/src/hooks/native_exception_chain.cpp adapter/src/hooks/exception_chain_x86.asm)
            target_link_options(native-exception-chain-tests PRIVATE /SAFESEH)
            target_include_directories(native-exception-chain-tests PRIVATE adapter/src)
            target_link_libraries(native-exception-chain-tests PRIVATE vector_game vector_adapter)
            add_test(NAME platform.native_exception_chain COMMAND native-exception-chain-tests)
        endif()
        add_executable(startup-tests tests/native/runtime/startup_tests.cpp)
        target_include_directories(startup-tests PRIVATE launcher/src adapter/src)
        target_link_libraries(startup-tests PRIVATE vector_game vector_adapter)
        if(MINGW)
            target_link_options(startup-tests PRIVATE -municode)
        endif()
        add_test(NAME platform.startup COMMAND startup-tests)
        set_tests_properties(platform.startup PROPERTIES TIMEOUT 20)
        add_library(package-fixture SHARED tests/native/packages/package_fixture.cpp)
        add_library(package-fixture-no-start SHARED tests/native/packages/package_fixture.cpp)
        file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/package-fixture.def" CONTENT "EXPORTS\n  vmod_start\n  vmod_stop\n")
        file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/package-fixture-no-start.def" CONTENT "EXPORTS\n  vmod_stop\n")
        foreach(fixture package-fixture package-fixture-no-start)
            target_sources(${fixture} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/${fixture}.def")
            target_link_libraries(${fixture} PRIVATE vmod::sdk)
        endforeach()
        add_executable(package-tests tests/native/packages/package_tests.cpp runtime/src/modules.cpp)
        target_link_libraries(package-tests PRIVATE vmod_catalog vmod_zip vmod_packages vmod_runtime)
        add_dependencies(package-tests package-fixture package-fixture-no-start)
        if(MINGW)
            target_link_options(package-tests PRIVATE -municode)
        endif()
        add_test(NAME platform.packages COMMAND package-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/manifest_contract.json"
            $<TARGET_FILE:package-fixture> $<TARGET_FILE:package-fixture-no-start>)
        add_executable(native-repair-tests tests/native/hooks/native_repair_tests.cpp
                       adapter/src/hooks/native_buffer_upload.cpp adapter/src/hooks/native_music_player.cpp)
        target_include_directories(native-repair-tests PRIVATE adapter/src)
        target_link_libraries(native-repair-tests PRIVATE vector_game vector_adapter ole32 strmiids ntdll)
        add_test(NAME platform.native_repairs COMMAND native-repair-tests)
        add_executable(round-control-tests tests/native/gameplay/round_control_tests.cpp
                       adapter/src/gameplay/game_round.cpp adapter/src/gameplay/game_capture.cpp)
        target_include_directories(round-control-tests PRIVATE adapter/src)
        target_link_libraries(round-control-tests PRIVATE vector_game vector_adapter vmod::sdk)
        add_test(NAME platform.round_control COMMAND round-control-tests)
        add_executable(simulation-scene-tests tests/native/gameplay/simulation_scene_tests.cpp adapter/src/simulation/game_simulation.cpp)
        add_executable(simulation-runner-tests tests/native/gameplay/simulation_runner_tests.cpp adapter/src/simulation/game_simulation_runners.cpp)
        target_include_directories(simulation-runner-tests PRIVATE adapter/src adapter/include)
        target_link_libraries(simulation-runner-tests PRIVATE vmod::sdk)
        add_test(NAME platform.simulation_runners COMMAND simulation-runner-tests)
        target_include_directories(simulation-scene-tests PRIVATE adapter/src adapter/include)
        target_link_libraries(simulation-scene-tests PRIVATE vmod::sdk)
        add_test(NAME platform.simulated_scene COMMAND simulation-scene-tests)
        add_test(NAME platform.simulated_scene_58 COMMAND simulation-scene-tests --geometry 58)
        add_executable(remote-actor-tests tests/native/rendering/remote_actor_tests.cpp adapter/src/actors/game_remote_actors.cpp
                       adapter/src/actors/game_remote_model.cpp adapter/src/actors/game_remote_renderer.cpp adapter/src/rendering/game_gl.cpp
                       adapter/src/gameplay/game_capture.cpp adapter/src/actors/game_pose_memory.cpp)
        target_include_directories(remote-actor-tests PRIVATE adapter/src)
        target_link_libraries(remote-actor-tests PRIVATE vector_adapter vmod::sdk user32)
        add_test(NAME platform.remote_actor_pose COMMAND remote-actor-tests)
        add_executable(remote-render-tests tests/native/rendering/remote_render_tests.cpp adapter/src/actors/game_remote_model.cpp
                       adapter/src/actors/game_remote_renderer.cpp adapter/src/rendering/game_gl.cpp)
        target_include_directories(remote-render-tests PRIVATE adapter/src)
        target_link_libraries(remote-render-tests PRIVATE vector_adapter vmod::sdk user32)
        add_test(NAME platform.remote_render COMMAND remote-render-tests)
        add_executable(menu-lifetime-tests tests/native/ui/menu_lifetime_tests.cpp ${GAME_MENU_SOURCES} adapter/src/rendering/game_png.cpp)
        target_include_directories(menu-lifetime-tests PRIVATE adapter/src adapter/include runtime/include "${CMAKE_CURRENT_BINARY_DIR}")
        target_link_libraries(menu-lifetime-tests PRIVATE vmod::sdk user32)
        add_test(NAME platform.menu_lifetime COMMAND menu-lifetime-tests)
        if(MSVC)
            add_executable(trampoline-tests tests/native/hooks/trampoline_tests.cpp adapter/src/hooks/trampolines.cpp)
            target_compile_features(trampoline-tests PRIVATE cxx_std_20)
            add_test(NAME platform.trampoline COMMAND trampoline-tests)
        endif()
        add_executable(input-tests tests/native/ui/input_tests.cpp adapter/src/input/game_input.cpp)
        target_compile_definitions(input-tests PRIVATE VECTOR_PERSONAL_DEBUG)
        target_include_directories(input-tests PRIVATE adapter/src)
        target_link_libraries(input-tests PRIVATE vmod::sdk user32 comctl32)
        add_test(NAME platform.input COMMAND input-tests)
        add_executable(tweaks-tests tests/native/gameplay/tweaks_tests.cpp adapter/src/gameplay/game_trick_access.cpp adapter/src/gameplay/game_tweaks.cpp adapter/src/ui/gameplay_buttons.cpp adapter/src/ui/game_startup_loading.cpp)
        target_include_directories(tweaks-tests PRIVATE adapter/src)
        target_link_libraries(tweaks-tests PRIVATE vector_game vector_adapter vmod_runtime)
        add_test(NAME platform.tweaks COMMAND tweaks-tests)
        add_executable(store-prices-tests tests/native/ui/store_prices_tests.cpp
                       adapter/src/ui/game_store_prices.cpp)
        target_include_directories(store-prices-tests PRIVATE adapter/src)
        target_link_libraries(store-prices-tests PRIVATE vector_game vector_adapter vmod::sdk)
        add_test(NAME platform.store_prices COMMAND store-prices-tests)
        add_executable(population-tests tests/native/ui/population_tests.cpp adapter/src/ui/game_population.cpp adapter/src/rendering/game_png.cpp)
        target_include_directories(population-tests PRIVATE adapter/src adapter/include "${CMAKE_CURRENT_BINARY_DIR}")
        target_link_libraries(population-tests PRIVATE vmod::sdk)
        target_compile_features(population-tests PRIVATE cxx_std_20)
        add_test(NAME platform.population COMMAND population-tests)
    endif()
endif()