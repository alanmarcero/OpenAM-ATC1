# OpenAM-ATC1: Quad-Filter ATC-1 Synthesizer Plugin
cmake_minimum_required(VERSION 3.22)

if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "")
    if(NOT CMAKE_OSX_ARCHITECTURES)
        set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "" FORCE)
    endif()
endif()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" ATC1_VERSION LIMIT_COUNT 1)
string(STRIP "${ATC1_VERSION}" ATC1_VERSION)

project(OpenAMATC1 VERSION ${ATC1_VERSION} LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options($<$<AND:$<CXX_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:CXX>>:/Zc:lambda>)

# Must be set AFTER project() so MSVC is defined; allow build.ps1 xwin override.
if(MSVC AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(CTest)

option(OPENAM_ATC1_TRADEMARK_FREE "Swap hardware branding to neutral OpenAM-ATC1 circuit labels" OFF)
set(_tf_def 0)
if(OPENAM_ATC1_TRADEMARK_FREE)
    set(_tf_def 1)
endif()

# Pure C++17 DSP + SysEx + parameter catalog core (zero JUCE dependency)
add_library(atc1_core STATIC
    sysex/Atc1Sysex.cpp
    dsp/Atc1Engine.cpp
)
set_target_properties(atc1_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(atc1_core PUBLIC dsp sysex)
target_compile_definitions(atc1_core PUBLIC OPENAM_ATC1_TRADEMARK_FREE=${_tf_def})
if(MSVC)
    target_compile_options(atc1_core PRIVATE /O2 /W4)
else()
    # -iquote prevents the repo VERSION file from shadowing C++ <version> on macOS APFS
    target_compile_options(atc1_core PUBLIC -iquote ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(atc1_core PRIVATE -O3 -Wall -Wextra -Wshadow -Wunreachable-code -Werror)
    if(APPLE)
        # Suppress Xcode 26 libc++ #warning when targeting macOS 10.13 x86_64 compatibility.
        target_compile_options(atc1_core PRIVATE "-Wno-#warnings")
    endif()
endif()

option(OPENAMATC1_BUILD_TESTS "Build standalone C++17 SysEx, parameter, and DSP tests" ON)
if(OPENAMATC1_BUILD_TESTS)
    add_executable(test_atc1_params tests/test_atc1_params.cpp)
    target_link_libraries(test_atc1_params PRIVATE atc1_core)

    add_executable(test_atc1_sysex tests/test_atc1_sysex.cpp)
    target_link_libraries(test_atc1_sysex PRIVATE atc1_core)

    add_executable(test_atc1_dsp tests/test_atc1_dsp.cpp)
    target_link_libraries(test_atc1_dsp PRIVATE atc1_core)
    if(MSVC)
        target_link_options(test_atc1_dsp PRIVATE /STACK:16777216)
    endif()

    if(NOT MSVC)
        foreach(_t test_atc1_params test_atc1_sysex test_atc1_dsp)
            target_compile_options(${_t} PRIVATE -O2 -Wall -Wextra -Wshadow -Wunreachable-code -Werror)
            if(APPLE)
                target_compile_options(${_t} PRIVATE "-Wno-#warnings")
            endif()
        endforeach()
    endif()

    add_test(NAME test_atc1_params COMMAND test_atc1_params)
    add_test(NAME test_atc1_sysex COMMAND test_atc1_sysex "${CMAKE_CURRENT_SOURCE_DIR}/presets")
    add_test(NAME test_atc1_dsp COMMAND test_atc1_dsp "${CMAKE_CURRENT_SOURCE_DIR}/presets")
endif()

option(OPENAMATC1_BUILD_PLUGIN "Build JUCE 8 VST3 / AU / LV2 / Standalone plugin" ON)
if(OPENAMATC1_BUILD_PLUGIN)
    set(OPENAMATC1_JUCE_DIR "" CACHE PATH "Path to local JUCE 8 checkout (empty: FetchContent 8.0.9)")
    if(OPENAMATC1_JUCE_DIR)
        add_subdirectory(${OPENAMATC1_JUCE_DIR} juce)
    else()
        include(FetchContent)
        FetchContent_Declare(juce
            GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
            GIT_TAG 8.0.9
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(juce)
    endif()

    set(OPENAMATC1_FORMATS VST3 Standalone)
    if(APPLE)
        list(APPEND OPENAMATC1_FORMATS AU)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND OPENAMATC1_FORMATS LV2)
    endif()

    juce_add_plugin(OpenAMATC1
        PRODUCT_NAME "OpenAM-ATC1"
        COMPANY_NAME "Alan Marcero"
        BUNDLE_ID "com.alanmarcero.openamatc1"
        LV2URI "https://github.com/alanmarcero/OpenAM-ATC1"
        PLUGIN_MANUFACTURER_CODE Amrc
        PLUGIN_CODE Atc1
        FORMATS ${OPENAMATC1_FORMATS}
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT TRUE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS TRUE
        COPY_PLUGIN_AFTER_BUILD FALSE
        VST3_CATEGORIES Instrument Synth
        AU_MAIN_TYPE kAudioUnitType_MusicDevice
        ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.png"
        MICROPHONE_PERMISSION_ENABLED TRUE)

    juce_add_binary_data(OpenAMATC1Data SOURCES
        fonts/ArchivoCondensed-Bold.ttf
        fonts/ArchivoSemiCondensed-Bold.ttf
        fonts/Jost-SemiBold.ttf
        fonts/JetBrainsMono-Medium.ttf
        fonts/OFL-Archivo.txt
        fonts/OFL-Jost.txt
        fonts/OFL-JetBrainsMono.txt
        presets/atc1_factory_1998_bank1.syx
        presets/atc1_factory_1998_bank2.syx
        presets/atc1_factory_1998_bank3.syx
        presets/atc1_factory_1998_bank4.syx
        presets/Alan_M_ATC1_Bank_A.syx
        presets/Alan_M_ATC1_Bank_A_names.txt)
    set_target_properties(OpenAMATC1Data PROPERTIES POSITION_INDEPENDENT_CODE ON)

    set(OPENAMATC1_PLUGIN_SOURCES
        src/PluginProcessor.cpp
        src/PluginEditor.cpp
        src/ui/Atc1Look.cpp
        src/ui/Atc1EditorDeck.cpp
        src/ui/Atc1Panel.cpp)

    target_sources(OpenAMATC1 PRIVATE ${OPENAMATC1_PLUGIN_SOURCES})
    target_include_directories(OpenAMATC1 PRIVATE dsp sysex src)

    if(NOT MSVC)
        set(_strict_flags "-Wall;-Wextra;-Wshadow;-Wunreachable-code;-Werror")
        if(APPLE)
            list(APPEND _strict_flags "-Wno-#warnings")
        endif()
        set_source_files_properties(${OPENAMATC1_PLUGIN_SOURCES}
            PROPERTIES COMPILE_OPTIONS "${_strict_flags}")
    endif()

    target_compile_definitions(OpenAMATC1 PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_DISPLAY_SPLASH_SCREEN=0
        JUCE_REPORT_APP_USAGE=0)

    target_link_libraries(OpenAMATC1
        PRIVATE
            atc1_core
            OpenAMATC1Data
            juce::juce_audio_utils
            $<$<PLATFORM_ID:Linux>:atomic>
        PUBLIC
            juce::juce_recommended_config_flags)

    if(APPLE)
        foreach(_suffix VST3 AU Standalone)
            set(_t "OpenAMATC1_${_suffix}")
            if(TARGET ${_t})
                add_custom_command(TARGET ${_t} POST_BUILD
                    COMMAND codesign --force --deep --sign - "$<TARGET_BUNDLE_DIR:${_t}>"
                    COMMENT "Ad-hoc signing ${_t} bundle"
                    VERBATIM)
            endif()
        endforeach()
    endif()

    option(OPENAMATC1_SNAPSHOT "Build headless UI screenshot and invariant tool" ON)
    if(OPENAMATC1_SNAPSHOT)
        juce_add_console_app(OpenAMATC1Shot PRODUCT_NAME "OpenAMATC1Shot")
        target_sources(OpenAMATC1Shot PRIVATE tools/snapshot.cpp ${OPENAMATC1_PLUGIN_SOURCES})
        target_include_directories(OpenAMATC1Shot PRIVATE dsp sysex src)
        if(NOT MSVC)
            set_source_files_properties(tools/snapshot.cpp ${OPENAMATC1_PLUGIN_SOURCES}
                PROPERTIES COMPILE_OPTIONS "${_strict_flags}")
        endif()
        target_compile_definitions(OpenAMATC1Shot PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_DISPLAY_SPLASH_SCREEN=0
            JUCE_REPORT_APP_USAGE=0
            JUCE_STANDALONE_APPLICATION=1
            JucePlugin_Build_Standalone=0
            JUCE_MODAL_LOOPS_PERMITTED=1
            OPENAM_ATC1_TRADEMARK_FREE=${_tf_def}
            JucePlugin_VersionString="${ATC1_VERSION}")
        target_link_libraries(OpenAMATC1Shot PRIVATE
            atc1_core
            OpenAMATC1Data
            juce::juce_audio_utils
            $<$<PLATFORM_ID:Linux>:atomic>
            juce::juce_recommended_config_flags)
        if(MSVC)
            target_link_options(OpenAMATC1Shot PRIVATE /STACK:16777216)
        endif()
        if(OPENAMATC1_BUILD_TESTS)
            add_test(NAME test_atc1_ui_shot
                     COMMAND OpenAMATC1Shot --test-ui
                     WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        endif()
    endif()
endif()
