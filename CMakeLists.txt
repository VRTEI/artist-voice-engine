cmake_minimum_required(VERSION 3.22)
project(ArtistVoiceEngine VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.6
    GIT_SHALLOW ON)
FetchContent_MakeAvailable(JUCE)

# Factory artist profile(s) embedded into the binary (copied to %APPDATA%/ArtistVoiceEngine/Profiles on first run)
juce_add_binary_data(AVEData SOURCES Profiles/madk1d.json)

juce_add_plugin(ArtistVoiceEngine
    COMPANY_NAME "AVE Audio"
    PLUGIN_MANUFACTURER_CODE Avea
    PLUGIN_CODE Avev
    FORMATS VST3
    PRODUCT_NAME "ARTIST VOICE ENGINE"
    VST3_CATEGORIES Fx
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(ArtistVoiceEngine PRIVATE
    Source/App/PluginProcessor.cpp
    Source/App/PluginEditor.cpp
    Source/App/ProfileStore.cpp)

target_compile_definitions(ArtistVoiceEngine PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(ArtistVoiceEngine
    PRIVATE
        AVEData
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

# DSP unit tests (no JUCE): cmake -DAVE_BUILD_TESTS=ON
option(AVE_BUILD_TESTS "Build standalone DSP tests" OFF)
if(AVE_BUILD_TESTS)
    add_executable(ave_engine_test tests/engine_test.cpp)
    add_executable(ave_analyzer_test tests/analyzer_test.cpp)
endif()
