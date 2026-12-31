cmake_minimum_required(VERSION 3.22)

project(unidaw VERSION 0.5.0 LANGUAGES C CXX)

# Compiler cache: every worktree builds the same engine (Tracktion + JUCE);
# with ccache a fresh worktree takes those objects from the cache. base_dir =
# repo root turns the absolute paths into relative ones, so worktrees in other
# folders hit the same entries. Only when ccache is installed; CCACHE_DISABLE=1
# or -DCMAKE_CXX_COMPILER_LAUNCHER=<other> turns it off. Measure:
# tools/measure_ccache.sh. The launcher is one generated script, not a list:
# JUCE hands it to the juceaide build as a single -D value.
find_program(UNIDAW_CCACHE_PROGRAM ccache)
if(UNIDAW_CCACHE_PROGRAM AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
    get_filename_component(dawd_repo_root ${CMAKE_CURRENT_SOURCE_DIR}/.. ABSOLUTE)
    file(WRITE ${CMAKE_BINARY_DIR}/ccache-launcher.tmp
         "#!/bin/sh\nCCACHE_BASEDIR='${dawd_repo_root}' exec '${UNIDAW_CCACHE_PROGRAM}' \"$@\"\n")
    file(CHMOD ${CMAKE_BINARY_DIR}/ccache-launcher.tmp FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
    configure_file(${CMAKE_BINARY_DIR}/ccache-launcher.tmp ${CMAKE_BINARY_DIR}/ccache-launcher COPYONLY)
    set(CMAKE_C_COMPILER_LAUNCHER ${CMAKE_BINARY_DIR}/ccache-launcher)
    set(CMAKE_CXX_COMPILER_LAUNCHER ${CMAKE_BINARY_DIR}/ccache-launcher)
    message(STATUS "ccache: ${UNIDAW_CCACHE_PROGRAM} (base_dir ${dawd_repo_root})")
else()
    # Without the launcher the compiler sees absolute paths, and __FILE__ in the
    # asserts of the engine would put the folder of the build machine into the
    # binary: paths relative to the repo root instead
    get_filename_component(dawd_repo_root ${CMAKE_CURRENT_SOURCE_DIR}/.. ABSOLUTE)
    add_compile_options("-ffile-prefix-map=${dawd_repo_root}/=")
endif()

set(TE_ADD_EXAMPLES OFF CACHE BOOL "" FORCE)
# Own engine/JUCE fixes (until upstream), see patches/apply.sh
execute_process(COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/patches/apply.sh RESULT_VARIABLE dawd_patch_result)
if(NOT dawd_patch_result EQUAL 0)
    message(FATAL_ERROR "dawd/patches/apply.sh failed")
endif()
# New patch version: new configure, so apply.sh applies it
file(GLOB dawd_patches CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/patches/*.patch)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/patches/apply.sh ${dawd_patches})

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../tracktion_engine tracktion_build)

juce_add_console_app(unidaw NEEDS_CURL FALSE NEEDS_WEB_BROWSER FALSE)
target_compile_definitions(unidaw PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_ALSA=1 JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_LV2=1 JUCE_USE_MP3AUDIOFORMAT=1)
# Controller profiles of the engine (Mackie Control, source/Mackie.cpp); which
# profiles start decides DawdEngineBehaviour::getDesiredControlSurfaces (none)
target_compile_definitions(unidaw PRIVATE TRACKTION_ENABLE_CONTROL_SURFACES=1)
# ARA 2 host of the engine: audio editors such as Acoustica work on the audio
# of a clip (source/Ara.h). Headers of the ARA SDK 2.3.0 (Apache-2.0) in vendor/
target_compile_definitions(unidaw PRIVATE TRACKTION_ENABLE_ARA=1 JUCE_PLUGINHOST_ARA=1)   # the second one: the scan marks ARA plugins
target_include_directories(unidaw PRIVATE ${CMAKE_SOURCE_DIR}/vendor/ARA_SDK)
# unidaw finds resources relative to the binary (source/Resources.h), not via
# paths into the source folder. For this, links lie next to the binary in the
# build folder — UI changes still take effect with a browser reload.
foreach(dawd_res ui kits models plugin-profiles test-projects guides views device-views ../recipes ../mcp launcher/unidaw-start)
    get_filename_component(dawd_res_name "${dawd_res}" NAME)
    add_custom_command(TARGET unidaw POST_BUILD COMMAND ${CMAKE_COMMAND} -E create_symlink
                       "${CMAKE_CURRENT_SOURCE_DIR}/${dawd_res}" "$<TARGET_FILE_DIR:unidaw>/${dawd_res_name}" VERBATIM)
endforeach()
target_compile_features(unidaw PRIVATE cxx_std_20)
# Op about (license, source code, third-party licenses; AGPLv3 § 13): version from
# project(), link to the public repo (default = homepage in
# mcp/manifest.json; a fork sets -DDAWD_SOURCE_URL=…, empty = no link),
# THIRD_PARTY_LICENSES.md of the repo root as bytes into the binary — the
# AppImage needs no source folder for this. If the file changes, the
# configure runs again; the header is only written on new content.
set(UNIDAW_SOURCE_URL "https://github.com/unihad/unidaw" CACHE STRING "Public source repository shown in the UI (About / Licenses)")
set(dawd_third_party_file ${CMAKE_SOURCE_DIR}/../THIRD_PARTY_LICENSES.md)
set(dawd_third_party_bytes "")
if(EXISTS ${dawd_third_party_file})
    file(READ ${dawd_third_party_file} dawd_third_party_hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," dawd_third_party_bytes "${dawd_third_party_hex}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${dawd_third_party_file})
else()
    # File is added later: the folder changes, the configure runs again
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/..)
endif()
file(WRITE ${CMAKE_BINARY_DIR}/generated/DawdAbout.h.tmp
     "// generiert von CMakeLists.txt (Op about)\n#pragma once\n"
     "#define UNIDAW_VERSION \"${PROJECT_VERSION}\"\n"
     "#define UNIDAW_SOURCE_URL \"${UNIDAW_SOURCE_URL}\"\n"
     "static const unsigned char dawdThirdPartyLicenses[] = { ${dawd_third_party_bytes} 0x00 };\n")
configure_file(${CMAKE_BINARY_DIR}/generated/DawdAbout.h.tmp ${CMAKE_BINARY_DIR}/generated/DawdAbout.h COPYONLY)
target_include_directories(unidaw PRIVATE ${CMAKE_BINARY_DIR}/generated)
# JACK backend (for pipewire-jack, UNIDAW_AUDIO=jack): only with headers
# (package libjack-jackd2-dev); JUCE loads libjack only at run time.
include(CheckIncludeFile)
check_include_file(jack/jack.h UNIDAW_HAVE_JACK)
if(UNIDAW_HAVE_JACK)
    target_compile_definitions(unidaw PRIVATE JUCE_JACK=1 JUCE_JACK_CLIENT_NAME="unidaw")
endif()
target_sources(unidaw PRIVATE
    source/main.cpp
    source/Resources.cpp
    source/Dawd.cpp
    source/LiveAnalyzer.cpp
    source/EngineHelpers.cpp
    source/Routing.cpp
    source/Feedback.cpp
    source/Sidechain.cpp
    source/ClipChain.cpp
    source/ClipAlias.cpp
    source/ClipLevel.cpp
    source/EditLimits.cpp
    source/InstrumentLayers.cpp
    source/ExternalMidi.cpp
    source/RecordedExpression.cpp
    source/Automation.cpp
    source/AutomationCapture.cpp
    source/Undo.cpp
    source/MusicAnalysis.cpp
    source/SampleLibrary.cpp
    source/Origins.cpp
    source/SoundIndex.cpp
    source/SoundFeatures.cpp
    source/Clap.cpp
    source/Transcription.cpp
    source/Separation.cpp
    source/DrumKitSeparation.cpp
    source/GuidedSplit.cpp
    source/PluginSettings.cpp
    source/Hearth.cpp
    source/HitShaper.cpp
    source/Girder.cpp
    source/PluginRandomness.cpp
    source/Limiter.cpp
    source/Saturator.cpp
    source/Ember.cpp
    source/Furnace.cpp
    source/BlastFurnace.cpp
    source/Ripple.cpp
    source/Sway.cpp
    source/Prowl.cpp
    source/TwinProwl.cpp
    source/Eddy.cpp
    source/Clangor.cpp
    source/Flank.cpp
    source/Guise.cpp
    source/Rung.cpp
    source/Modular.cpp
    source/ModMatrix.cpp
    source/SplitFlank.cpp
    source/Relay.cpp
    source/Oxbow.cpp
    source/Skein.cpp
    source/Encore.cpp
    source/Refrain.cpp
    source/Sheen.cpp
    source/Broadsheet.cpp
    source/Rotunda.cpp
    source/Shard.cpp
    source/Stairwell.cpp
    source/ToneDrive.cpp
    source/CrestClipper.cpp
    source/Gravel.cpp
    source/Presets.cpp
    source/PluginProfiles.cpp
    source/Interface.cpp
    source/PluginWindows.cpp
    source/XErrors.cpp
    source/Osc.cpp
    source/Link.cpp
    source/Push2.cpp
    source/Push2Display.cpp
    source/MidiLearn.cpp
    source/Mackie.cpp
    source/PluginSandbox.cpp
    source/PluginHost.cpp
    source/Ara.cpp
    source/RecordSession.cpp
    source/Capture.cpp
    source/AgentCli.cpp
    source/OpRegistry.cpp
    source/ops/Session.cpp
    source/ops/Tree.cpp
    source/ops/Projects.cpp
    source/ops/Audio.cpp
    source/ops/Compact.cpp
    source/ops/Sections.cpp
    source/ops/Video.cpp
    source/ops/Media.cpp
    source/ops/Select.cpp
    source/ops/Processing.cpp
    source/ops/Freeze.cpp
    source/ops/Layers.cpp
    source/ops/ClipFx.cpp
    source/ops/PitchCorrection.cpp
    source/ops/Repair.cpp
    source/ops/Groups.cpp
    source/ops/MixSnapshots.cpp
    source/ops/References.cpp
    source/ops/SongGoal.cpp
    source/ops/Decisions.cpp
    source/ops/TakeRatings.cpp
    source/ops/TrackPresets.cpp
    source/ops/Comp.cpp
    source/ops/Analysis.cpp
    source/ops/AnalysisSource.cpp
    source/ops/Voice.cpp
    source/ops/Drums.cpp
    source/DrumAnalysis.cpp
    source/VoiceAnalysis.cpp
    source/PitchCorrection.cpp
    source/AudioRepair.cpp
    source/Slicing.cpp
    source/ops/Library.cpp
    source/ops/Presets.cpp
    source/ops/SoundMatch.cpp
    source/ops/PluginPreview.cpp
    source/ops/Recipes.cpp
    source/ops/Stems.cpp
    source/ops/Automation.cpp
    source/ops/View.cpp
    source/ops/Interface.cpp
    source/ops/Capture.cpp
    source/ops/Agent.cpp
    source/ops/Osc.cpp
    source/ops/Link.cpp
    source/ops/Push2.cpp
    source/ops/MidiLearn.cpp
    source/ops/Mackie.cpp
    source/ops/TestProjects.cpp
    source/ops/Guides.cpp
    source/ops/Views.cpp
    source/ops/DeviceViews.cpp
    source/ops/UiComments.cpp
    source/ops/Search.cpp
    source/ops/Ara.cpp)
target_link_libraries(unidaw PRIVATE tracktion::tracktion_engine)
target_link_libraries(unidaw PRIVATE "-latomic")
# Audio interface controls (Interface.cpp) via alsa-lib
target_link_libraries(unidaw PRIVATE asound)

# ML ops (audioToMidi, separateStems): ONNX Runtime is not in the repo —
# tools/fetch_ml.sh loads it into third_party/; without it the ops stay off
set(UNIDAW_ORT_DIR "${CMAKE_SOURCE_DIR}/third_party/onnxruntime-linux-x64-1.31.0")
if (EXISTS "${UNIDAW_ORT_DIR}/lib/libonnxruntime.so")
    message(STATUS "unidaw: ONNX Runtime found — ML ops enabled")
    target_include_directories(unidaw PRIVATE "${UNIDAW_ORT_DIR}/include")
    target_link_libraries(unidaw PRIVATE "${UNIDAW_ORT_DIR}/lib/libonnxruntime.so")
    target_compile_definitions(unidaw PRIVATE UNIDAW_WITH_ONNX=1)
    set_target_properties(unidaw PROPERTIES BUILD_RPATH "${UNIDAW_ORT_DIR}/lib")
else()
    message(STATUS "unidaw: ONNX Runtime missing — run tools/fetch_ml.sh for the ML ops")
endif()

# Timestretch/pitch for audio clips: Rubberband (GPL) as single-file build
# of the engine, if tools/fetch_ml.sh has fetched the sources
if (EXISTS "${CMAKE_SOURCE_DIR}/third_party/rubberband/single/RubberBandSingle.cpp")
    message(STATUS "unidaw: Rubberband found — time-stretch enabled")
    target_include_directories(unidaw PRIVATE "${CMAKE_SOURCE_DIR}/third_party")
    target_compile_definitions(unidaw PRIVATE TRACKTION_ENABLE_TIMESTRETCH_RUBBERBAND=1 TRACKTION_BUILD_RUBBERBAND=1 UNIDAW_WITH_RUBBERBAND=1)
else()
    message(STATUS "unidaw: Rubberband missing — run tools/fetch_ml.sh for time-stretch")
endif()

# Ableton Link (GPL-2.0-or-later, header only, with standalone Asio), if
# tools/fetch_ml.sh has fetched the sources: only source/Link.cpp sees it.
# The engine's own Link class stays off (one session per edit)
set(UNIDAW_LINK_DIR "${CMAKE_SOURCE_DIR}/third_party/ableton-link")
if (EXISTS "${UNIDAW_LINK_DIR}/include/ableton/Link.hpp" AND EXISTS "${UNIDAW_LINK_DIR}/modules/asio-standalone/asio/include/asio.hpp")
    message(STATUS "unidaw: Ableton Link found — tempo and transport sync enabled")
    set_source_files_properties(source/Link.cpp PROPERTIES
        INCLUDE_DIRECTORIES "${UNIDAW_LINK_DIR}/include;${UNIDAW_LINK_DIR}/modules/asio-standalone/asio/include"
        COMPILE_DEFINITIONS "UNIDAW_WITH_LINK=1;LINK_PLATFORM_UNIX=1;LINK_PLATFORM_LINUX=1;ASIO_STANDALONE=1;ASIO_NO_TYPEID=1;ASIO_VERSION_NAMESPACE=unidaw_link_asio")
else()
    message(STATUS "unidaw: Ableton Link missing — run tools/fetch_ml.sh for tempo sync with other apps")
endif()
