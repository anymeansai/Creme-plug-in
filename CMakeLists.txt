cmake_minimum_required(VERSION 3.22)

# Must be set before project(): the oldest macOS the plug-in will load on.
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "Minimum macOS version")

project(Creme VERSION 0.2.0 LANGUAGES C CXX)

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
option(CREME_COPY_PLUGIN_AFTER_BUILD "Copy the built plug-in into the user's plug-in folders" OFF)
option(CREME_ENABLE_LTO "Enable link-time optimisation in Release builds" ON)
# Off: the plug-in works without a licence key, as test builds do. On: it passes the audio through
# untouched and shows the key panel until this computer is activated (see docs/ACTIVATION.md).
option(CREME_REQUIRE_ACTIVATION "Lock the plug-in until this computer is activated with a licence key" OFF)

# ---------------------------------------------------------------------------
# JUCE (pinned). Point FETCHCONTENT_SOURCE_DIR_JUCE at a local checkout to
# skip the download. Keep it at 8.0.11 or later: from there JUCE bundles the
# VST3 SDK 3.8.0, which is MIT-licensed (see THIRD_PARTY_NOTICES.md); earlier
# JUCE bundles VST3 SDK 3.7.x, under Steinberg's withdrawn proprietary licence
# or the GPLv3.
# ---------------------------------------------------------------------------
include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.18-security
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(JUCE)

# The pin above is not enough on its own: FETCHCONTENT_SOURCE_DIR_JUCE can point a build at any JUCE
# checkout. Refuse one whose VST3 SDK is older than 3.8.0 (not MIT-licensed).
file(GLOB CREME_VST3_TYPES_H "${juce_SOURCE_DIR}/modules/*/format_types/VST3_SDK/pluginterfaces/vst/vsttypes.h")
set(CREME_VST3_SDK_VERSION "")
if(CREME_VST3_TYPES_H)
    list(GET CREME_VST3_TYPES_H 0 CREME_VST3_TYPES_H)
    file(STRINGS "${CREME_VST3_TYPES_H}" CREME_VST3_VERSION_LINE REGEX "define[ \t]+kVstVersionString")
    if(CREME_VST3_VERSION_LINE MATCHES "VST ([0-9]+\\.[0-9]+(\\.[0-9]+)?)")
        set(CREME_VST3_SDK_VERSION "${CMAKE_MATCH_1}")
    endif()
endif()
if(NOT CREME_VST3_SDK_VERSION OR CREME_VST3_SDK_VERSION VERSION_LESS 3.8.0)
    message(FATAL_ERROR "The JUCE in ${juce_SOURCE_DIR} bundles VST3 SDK '${CREME_VST3_SDK_VERSION}'. "
        "Crème must be built with VST3 SDK 3.8.0 or later (MIT License): use JUCE 8.0.11 or later.")
endif()
message(STATUS "VST3 SDK ${CREME_VST3_SDK_VERSION} (from ${juce_SOURCE_DIR})")

# ---------------------------------------------------------------------------
# Sources
# ---------------------------------------------------------------------------
file(GLOB_RECURSE CREME_DSP_SOURCES  CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp/*.cpp")
file(GLOB_RECURSE CREME_UI_SOURCES   CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/ui/*.cpp")
file(GLOB         CREME_FONT_ASSETS  CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/*.ttf")
file(GLOB         CREME_LICENSING_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/licensing/*.cpp")
file(GLOB         CREME_UPDATE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/update/*.cpp")

set(CREME_COMMON_DEFINITIONS
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_REPORT_APP_USAGE=0
    CREME_VERSION_STRING="${PROJECT_VERSION}")

# Monocypher 4.0.3 (BSD-2-Clause or CC0; third_party/monocypher/LICENCE.md): Ed25519 with SHA-512,
# used only to check the signature on a licence. Built as it comes, without the project's warnings.
add_library(CremeMonocypher STATIC
    third_party/monocypher/monocypher.c
    third_party/monocypher/monocypher-ed25519.c)
target_include_directories(CremeMonocypher SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/monocypher")
set_target_properties(CremeMonocypher PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)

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
# VST3 everywhere; on Apple platforms also an Audio Unit (Logic Pro, GarageBand and other AU hosts).
set(CREME_FORMATS VST3)
if(APPLE)
    list(APPEND CREME_FORMATS AU)
endif()

juce_add_plugin(Creme
    VERSION                     ${PROJECT_VERSION}
    COMPANY_NAME                "AnyMeans"
    BUNDLE_ID                   "com.anymeans.creme"
    PLUGIN_MANUFACTURER_CODE    Anym
    PLUGIN_CODE                 Crme
    FORMATS                     ${CREME_FORMATS}
    PRODUCT_NAME                "Creme"
    DESCRIPTION                 "High-frequency air enhancer"
    IS_SYNTH                    FALSE
    NEEDS_MIDI_INPUT            FALSE
    NEEDS_MIDI_OUTPUT           FALSE
    IS_MIDI_EFFECT              FALSE
    # The key panel needs the keyboard: on a Mac, JUCE puts a plug-in view that does not ask for it in
    # the host's window as one that ignores key presses, so a key could only be pasted from the field's
    # menu, never typed. A build that needs no activation stays as it was.
    EDITOR_WANTS_KEYBOARD_FOCUS ${CREME_REQUIRE_ACTIVATION}
    VST3_CATEGORIES             Fx EQ
    COPY_PLUGIN_AFTER_BUILD     ${CREME_COPY_PLUGIN_AFTER_BUILD})

target_sources(Creme PRIVATE
    src/PluginProcessor.cpp
    src/Parameters.cpp
    ${CREME_DSP_SOURCES}
    ${CREME_UI_SOURCES}
    ${CREME_LICENSING_SOURCES}
    ${CREME_UPDATE_SOURCES})

target_include_directories(Creme PRIVATE src)
target_compile_definitions(Creme PUBLIC ${CREME_COMMON_DEFINITIONS} JUCE_MODAL_LOOPS_PERMITTED=0
    CREME_REQUIRE_ACTIVATION=$<IF:$<BOOL:${CREME_REQUIRE_ACTIVATION}>,1,0>)

target_link_libraries(Creme
    PRIVATE
        CremeAssets
        CremeMonocypher
        juce::juce_audio_processors
        juce::juce_cryptography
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

    # Licence activation: the key, the licence check, the store's replies through a fake transport,
    # the stored licence, and the processor and editor driven as a host would drive them. And the
    # update check (tests/update): versions, the store's replies, once a day, the notice in the
    # editor. Nothing here reaches the network or the user's own settings.
    file(GLOB CREME_ACTIVATION_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/activation/*.cpp"
                                                              "${CMAKE_CURRENT_SOURCE_DIR}/tests/update/*.cpp")

    juce_add_console_app(CremeActivationTests PRODUCT_NAME "CremeActivationTests")
    target_sources(CremeActivationTests PRIVATE
        ${CREME_ACTIVATION_TEST_SOURCES}
        src/PluginProcessor.cpp
        src/Parameters.cpp
        ${CREME_DSP_SOURCES}
        ${CREME_UI_SOURCES}
        ${CREME_LICENSING_SOURCES}
        ${CREME_UPDATE_SOURCES})
    target_include_directories(CremeActivationTests PRIVATE src tests)
    # The tests pump the message loop by hand, which the plug-in itself never does.
    target_compile_definitions(CremeActivationTests PRIVATE
        ${CREME_COMMON_DEFINITIONS}
        JUCE_MODAL_LOOPS_PERMITTED=1
        JucePlugin_Name="Creme"
        CREME_REQUIRE_ACTIVATION=$<IF:$<BOOL:${CREME_REQUIRE_ACTIVATION}>,1,0>)
    target_link_libraries(CremeActivationTests
        PRIVATE
            CremeAssets
            CremeMonocypher
            juce::juce_audio_processors
            juce::juce_cryptography
            juce::juce_dsp
            juce::juce_gui_basics
        PUBLIC
            CremeBuildFlags)

    add_test(NAME CremeActivationTests COMMAND CremeActivationTests)
endif()

# ---------------------------------------------------------------------------
# UI snapshot tool: renders the editor in every theme to PNG files
# ---------------------------------------------------------------------------
if(CREME_BUILD_TOOLS)
    juce_add_console_app(CremeSnapshot PRODUCT_NAME "CremeSnapshot")
    target_sources(CremeSnapshot PRIVATE
        tools/Snapshot.cpp
        src/Parameters.cpp
        ${CREME_UI_SOURCES}
        ${CREME_LICENSING_SOURCES}
        ${CREME_UPDATE_SOURCES})
    target_include_directories(CremeSnapshot PRIVATE src)
    # The tool pumps the message loop by hand, which the plug-in itself never does.
    target_compile_definitions(CremeSnapshot PRIVATE ${CREME_COMMON_DEFINITIONS} JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(CremeSnapshot
        PRIVATE
            CremeAssets
            CremeMonocypher
            juce::juce_audio_processors
            juce::juce_cryptography
            juce::juce_gui_basics
        PUBLIC
            CremeBuildFlags)
endif()
