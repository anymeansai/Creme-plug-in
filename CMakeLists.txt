cmake_minimum_required(VERSION 3.22)

# Must be set before project(): the oldest macOS the plug-in will load on.
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "Minimum macOS version")

project(Creme VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Link the MSVC runtime statically so the plug-in has no redistributable dependency.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(MSVC)
    add_compile_options(/utf-8)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(CREME_BUILD_TESTS "Build the DSP test runner" ON)
option(CREME_BUILD_TOOLS "Build the headless UI snapshot tool" ON)
option(CREME_COPY_PLUGIN_AFTER_BUILD "Copy the built plug-in into the user's VST3 folder" OFF)
option(CREME_ENABLE_LTO "Enable link-time optimisation in Release builds" ON)

# ---------------------------------------------------------------------------
# JUCE (pinned). Point FETCHCONTENT_SOURCE_DIR_JUCE at a local checkout to
# skip the download.
# ---------------------------------------------------------------------------
include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.9
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(JUCE)

# ---------------------------------------------------------------------------
# Sources
# ---------------------------------------------------------------------------
file(GLOB_RECURSE CREME_DSP_SOURCES  CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp/*.cpp")
file(GLOB_RECURSE CREME_UI_SOURCES   CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/ui/*.cpp")
file(GLOB         CREME_FONT_ASSETS  CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/*.ttf")

set(CREME_COMMON_DEFINITIONS
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_REPORT_APP_USAGE=0
    CREME_VERSION_STRING="${PROJECT_VERSION}")

juce_add_binary_data(CremeAssets
    HEADER_NAME CremeAssets.h
    NAMESPACE   CremeAssets
    SOURCES     ${CREME_FONT_ASSETS})

add_library(CremeBuildFlags INTERFACE)
target_link_libraries(CremeBuildFlags INTERFACE
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)
if(CREME_ENABLE_LTO)
    target_link_libraries(CremeBuildFlags INTERFACE juce::juce_recommended_lto_flags)
endif()

# ---------------------------------------------------------------------------
# The plug-in
# ---------------------------------------------------------------------------
juce_add_plugin(Creme
    VERSION                     ${PROJECT_VERSION}
    COMPANY_NAME                "Anymeans"
    BUNDLE_ID                   "com.anymeans.creme"
    PLUGIN_MANUFACTURER_CODE    Anym
    PLUGIN_CODE                 Crme
    FORMATS                     VST3
    PRODUCT_NAME                "Creme"
    DESCRIPTION                 "High-frequency air enhancer"
    IS_SYNTH                    FALSE
    NEEDS_MIDI_INPUT            FALSE
    NEEDS_MIDI_OUTPUT           FALSE
    IS_MIDI_EFFECT              FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES             Fx EQ
    COPY_PLUGIN_AFTER_BUILD     ${CREME_COPY_PLUGIN_AFTER_BUILD})

target_sources(Creme PRIVATE
    src/PluginProcessor.cpp
    src/Parameters.cpp
    ${CREME_DSP_SOURCES}
    ${CREME_UI_SOURCES})

target_include_directories(Creme PRIVATE src)
target_compile_definitions(Creme PUBLIC ${CREME_COMMON_DEFINITIONS} JUCE_MODAL_LOOPS_PERMITTED=0)

target_link_libraries(Creme
    PRIVATE
        CremeAssets
        juce::juce_audio_processors
        juce::juce_dsp
        juce::juce_gui_basics
    PUBLIC
        CremeBuildFlags)

# ---------------------------------------------------------------------------
# DSP tests (engine only, no UI)
# ---------------------------------------------------------------------------
if(CREME_BUILD_TESTS)
    file(GLOB CREME_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp")

    juce_add_console_app(CremeTests PRODUCT_NAME "CremeTests")
    target_sources(CremeTests PRIVATE ${CREME_TEST_SOURCES} ${CREME_DSP_SOURCES})
    target_include_directories(CremeTests PRIVATE src)
    target_compile_definitions(CremeTests PRIVATE
        ${CREME_COMMON_DEFINITIONS}
        CREME_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
    target_link_libraries(CremeTests
        PRIVATE
            juce::juce_audio_basics
            juce::juce_dsp
        PUBLIC
            CremeBuildFlags)

    enable_testing()
    add_test(NAME CremeDspTests COMMAND CremeTests)
endif()

# ---------------------------------------------------------------------------
# UI snapshot tool: renders the editor in every theme to PNG files
# ---------------------------------------------------------------------------
if(CREME_BUILD_TOOLS)
    juce_add_console_app(CremeSnapshot PRODUCT_NAME "CremeSnapshot")
    target_sources(CremeSnapshot PRIVATE
        tools/Snapshot.cpp
        src/Parameters.cpp
        ${CREME_UI_SOURCES})
    target_include_directories(CremeSnapshot PRIVATE src)
    # The tool pumps the message loop by hand, which the plug-in itself never does.
    target_compile_definitions(CremeSnapshot PRIVATE ${CREME_COMMON_DEFINITIONS} JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(CremeSnapshot
        PRIVATE
            CremeAssets
            juce::juce_audio_processors
            juce::juce_gui_basics
        PUBLIC
            CremeBuildFlags)
endif()
