cmake_minimum_required(VERSION 3.22)

# ARA 2 test plugin of the suite (ara_clip_flow): an audio editor whose only
# edit is the level of a clip. tests/run_tests.py builds it when it is missing.
project(testara VERSION 0.1.0 LANGUAGES C CXX)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../tracktion_engine/modules/juce juce_build)
juce_set_ara_sdk_path(${CMAKE_CURRENT_SOURCE_DIR}/../../dawd/vendor/ARA_SDK)

juce_add_plugin(testara
    PLUGIN_MANUFACTURER_CODE Unid
    PLUGIN_CODE Ta01
    FORMATS VST3
    COMPANY_NAME "unihad"
    BUNDLE_ID "com.unihad.testara"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_ARA_EFFECT TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(testara PRIVATE TestAra.cpp)
target_compile_definitions(testara PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(testara PRIVATE juce::juce_audio_utils)
