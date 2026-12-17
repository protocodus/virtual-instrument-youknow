cmake_minimum_required(VERSION 3.22)

if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

option(YOUKNOW_BUILD_UNIVERSAL "Build arm64 and x86_64 slices on macOS" ON)
option(YOUKNOW_ENABLE_SANITIZERS "Build everything with ASan and UBSan" OFF)
if(YOUKNOW_ENABLE_SANITIZERS)
    # Set before project() so every target, and the instrumented-build
    # detection below, sees the same flags.
    string(APPEND CMAKE_CXX_FLAGS_INIT
        " -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all -fno-omit-frame-pointer")
    string(APPEND CMAKE_C_FLAGS_INIT
        " -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all -fno-omit-frame-pointer")
    string(APPEND CMAKE_EXE_LINKER_FLAGS_INIT " -fsanitize=address,undefined,float-cast-overflow")
    string(APPEND CMAKE_SHARED_LINKER_FLAGS_INIT " -fsanitize=address,undefined,float-cast-overflow")
    string(APPEND CMAKE_MODULE_LINKER_FLAGS_INIT " -fsanitize=address,undefined,float-cast-overflow")
endif()

# These must be established before project() so CMake's compiler checks use the
# same deployment target and architectures as the final plug-in.
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
        set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING
            "Minimum supported macOS version")
    endif()

    if(YOUKNOW_BUILD_UNIVERSAL AND NOT DEFINED CMAKE_OSX_ARCHITECTURES)
        set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING
            "macOS architectures")
    endif()
endif()

# C is required in addition to C++: JUCE's macOS plug-in wrappers (AU, Standalone)
# compile C/Objective-C sources. Restricting this to CXX breaks non-Xcode
# generators (Ninja/Makefiles) with a missing CMAKE_C_COMPILE_OBJECT error.
project(YouKnow VERSION 1.5.1 LANGUAGES C CXX)

# Keep the three-part host version stable; the build identity X.Y.Z-build.<run>
# (portfolio standard B4/B5) names downloads and appears in About YouKnow and
# macOS CFBundleVersion. Every job of one run shares the run number.
set(youknow_default_build_number "1")
if(DEFINED ENV{GITHUB_RUN_NUMBER} AND NOT "$ENV{GITHUB_RUN_NUMBER}" STREQUAL "")
    set(youknow_default_build_number "$ENV{GITHUB_RUN_NUMBER}")
endif()
set(YOUKNOW_BUILD_NUMBER "${youknow_default_build_number}" CACHE STRING
    "Build identifier: positive integer, optionally followed by .attempt")
if(NOT YOUKNOW_BUILD_NUMBER MATCHES "^[1-9][0-9]*(\\.[1-9][0-9]*)?$")
    message(FATAL_ERROR "YOUKNOW_BUILD_NUMBER must be a positive integer or run.attempt")
endif()
set(YOUKNOW_DISTRIBUTION_VERSION "${PROJECT_VERSION}-build.${YOUKNOW_BUILD_NUMBER}"
    CACHE INTERNAL "Version used in customer download filenames" FORCE)
set(YOUKNOW_DISPLAY_VERSION "${YOUKNOW_DISTRIBUTION_VERSION}")
message(STATUS "YouKnow ${YOUKNOW_DISPLAY_VERSION}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The DSP is split across static-library translation units, so the plug-in's
# own LTO flags cannot optimise through that archive unless the library was
# compiled for IPO too.  Release IPO keeps the equations unchanged while
# allowing the linker to optimise the complete audio path.  Scope it to the
# shipping library and plug-in targets (not all test/tool executables), respect
# an explicit caller choice, and fall back cleanly on toolchains without IPO.
set(YOUKNOW_ENABLE_RELEASE_IPO OFF)
if(NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION
   AND NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT YOUKNOW_IPO_SUPPORTED
                        OUTPUT YOUKNOW_IPO_ERROR
                        LANGUAGES C CXX)
    if(YOUKNOW_IPO_SUPPORTED)
        set(YOUKNOW_ENABLE_RELEASE_IPO ON)
    else()
        message(STATUS "Release IPO unavailable: ${YOUKNOW_IPO_ERROR}")
    endif()
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Choose the type of build" FORCE)
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(YOUKNOW_BUILD_PLUGIN "Build the JUCE plug-in and standalone app" ON)
option(YOUKNOW_BUILD_CLAP "Build the CLAP plug-in alongside the JUCE formats" ON)
set(YOUKNOW_JUCE_PATH "" CACHE PATH
    "Optional path to a local JUCE 8.0.14 checkout (avoids downloading JUCE)")
option(YOUKNOW_REQUIRE_PYTHON_TESTS "Fail to configure without the interpreter the Python checks need" OFF)

include(CTest)

set(YOUKNOW_DSP_SOURCES
    Source/DSP/YouKnowEngine.cpp
    Source/DSP/YouKnowFirmwareTrace.cpp
    Source/DSP/YouKnowFirmwareSerialTrace.cpp
    Source/DSP/YouKnowFirmwareAssignerTrace.cpp
    Source/DSP/YouKnowFirmwareAssignerScheduler.cpp
    Source/DSP/YouKnowOriginalPerformance.cpp
    Source/DSP/YouKnowFirmwareAssignerAudioBridge.cpp
    Source/DSP/YouKnowFirmwareUartTrace.cpp
    Source/DSP/YouKnowFirmwareSerialPinDecoder.cpp
    Source/DSP/YouKnowChorus.cpp
    Source/DSP/YouKnowPanel.cpp
    Source/DSP/YouKnowPresets.cpp
    Source/DSP/YouKnowSysEx.cpp)
set(YOUKNOW_DSP_HEADERS
    Source/DSP/YouKnowCompatibility.h
    Source/DSP/YouKnowBa662Noise.h
    Source/DSP/YouKnowCommonVcaControlNoise.h
    Source/DSP/YouKnowEngine.h
    Source/DSP/YouKnowFirmwareTrace.h
    Source/DSP/YouKnowFirmwareProgram.h
    Source/DSP/YouKnowFirmwareInstructionIndex.h
    Source/DSP/YouKnowFirmwareSerialTrace.h
    Source/DSP/YouKnowFirmwareSerialProgram.h
    Source/DSP/YouKnowFirmwareAssignerTrace.h
    Source/DSP/YouKnowFirmwareAssignerProgram.h
    Source/DSP/YouKnowFirmwareAssignerScheduler.h
    Source/DSP/YouKnowOriginalPerformance.h
    Source/DSP/YouKnowFirmwareAssignerAudioBridge.h
    Source/DSP/YouKnowFirmwareAssignerSchedulerProgram.h
    Source/DSP/YouKnowFirmwareAssignerIo.h
    Source/DSP/YouKnowFirmwareUartTrace.h
    Source/DSP/YouKnowFirmwareSerialPinDecoder.h
    Source/DSP/YouKnowDcoTemperature.h
    Source/DSP/YouKnowDcoComponents.h
    Source/DSP/YouKnowVoiceResidualEstimates.h
    Source/DSP/YouKnowDcoReset.h
    Source/DSP/YouKnowControlDac.h
    Source/DSP/YouKnowEnvelopeHold.h
    Source/DSP/YouKnowChorusBucketNoise.h
    Source/DSP/YouKnowChorusMuteDrive.h
    Source/DSP/YouKnowProductFidelity.h
    Source/DSP/YouKnowProductHardwareRealism.h
    Source/DSP/YouKnowActiveProductFidelity.h
    Source/DSP/YouKnowVcaControl.h
    Source/DSP/YouKnowEvidenceVca.h
    Source/DSP/YouKnowCoupledMixer.h
    Source/DSP/YouKnowSubLevel.h
    Source/DSP/YouKnowWrightOmega.h
    Source/DSP/YouKnowReferenceVcf.h
    Source/DSP/YouKnowChorus.h
    Source/DSP/YouKnowNoiseCalibration.h
    Source/DSP/YouKnowNoiseC41.h
    Source/DSP/YouKnowOtaShotNoise.h
    Source/DSP/YouKnowVoiceVcaAntialias.h
    Source/DSP/YouKnowVoiceRateIsland.h
    Source/DSP/YouKnowFinite.h
    Source/DSP/YouKnowCutoffReconstruction.h
    Source/DSP/YouKnowVcaControlReconstruction.h
    Source/DSP/YouKnowOutputSummerAntialias.h
    Source/DSP/YouKnowChorusRateIsland.h
    Source/DSP/YouKnowHighPassSwitch.h
    Source/DSP/YouKnowPwmControl.h
    Source/DSP/YouKnowOutputJack.h
    Source/DSP/YouKnowHeadphoneOutput.h
    Source/DSP/YouKnowOutputNetwork.h
    Source/DSP/YouKnowPanel.h
    Source/DSP/YouKnowPresets.h
    Source/DSP/YouKnowSysEx.h)

add_subdirectory(External/ProtocodusDSP)

add_library(YouKnowDSP STATIC
    ${YOUKNOW_DSP_SOURCES}
    ${YOUKNOW_DSP_HEADERS})

target_include_directories(YouKnowDSP
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Source")
target_link_libraries(YouKnowDSP PUBLIC Protocodus::DSP)
target_compile_features(YouKnowDSP PUBLIC cxx_std_20)
set_target_properties(YouKnowDSP PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(YOUKNOW_ENABLE_RELEASE_IPO)
    set_target_properties(YouKnowDSP PROPERTIES INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    # Fat LTO objects on GCC allow non-LTO test/tool executables to link
    # against YouKnowDSP without enabling LTO across all 146 test targets.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(YouKnowDSP PRIVATE
            $<$<CONFIG:Release>:-ffat-lto-objects>)
    endif()
endif()

if(MSVC)
    target_compile_options(YouKnowDSP PRIVATE /W4 /permissive-)
else()
    target_compile_options(YouKnowDSP PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Clang libFuzzer target for the same harness (U4). It compiles its own DSP
# copy so coverage reaches the engine without instrumenting shipping targets.
option(YOUKNOW_BUILD_FUZZER "Build the Clang libFuzzer DSP input harness" OFF)
if(YOUKNOW_BUILD_FUZZER)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "YOUKNOW_BUILD_FUZZER requires Clang and libFuzzer")
    endif()
    add_executable(YouKnowDspFuzz Tests/DspFuzz.cpp ${YOUKNOW_DSP_SOURCES})
    target_include_directories(YouKnowDspFuzz PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Source")
    target_link_libraries(YouKnowDspFuzz PRIVATE Protocodus::DSP)
    target_compile_features(YouKnowDspFuzz PRIVATE cxx_std_20)
    target_compile_options(YouKnowDspFuzz PRIVATE
        -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all
        -fno-omit-frame-pointer)
    target_link_options(YouKnowDspFuzz PRIVATE -fsanitize=fuzzer,address,undefined)
endif()

if(YOUKNOW_BUILD_PLUGIN)
    if(YOUKNOW_JUCE_PATH)
        if(NOT EXISTS "${YOUKNOW_JUCE_PATH}/CMakeLists.txt")
            message(FATAL_ERROR
                "YOUKNOW_JUCE_PATH does not contain a JUCE CMakeLists.txt: ${YOUKNOW_JUCE_PATH}")
        endif()
        add_subdirectory("${YOUKNOW_JUCE_PATH}"
                         "${CMAKE_CURRENT_BINARY_DIR}/JUCE" EXCLUDE_FROM_ALL)
    else()
        include(FetchContent)
        FetchContent_Declare(
            JUCE
            # JUCE 8.0.14, pinned to its immutable release commit and archive
            # checksum so automated release builds cannot follow a moved tag.
            URL https://github.com/juce-framework/JUCE/archive/2cdfca8feb300fb424002ba2c2751569e5bacb64.tar.gz
            URL_HASH SHA256=814019716960a16f8f850a1593eeb56e2f21910aff2d673f7d3513b4ebaf251d)
        FetchContent_MakeAvailable(JUCE)
    endif()

    if(YOUKNOW_BUILD_CLAP)
        include(FetchContent)
        # This wrapper supports JUCE 8's headless audio processor module. Its
        # immutable commit also pins the clap and clap-helpers submodule commits;
        # recursive checkout must not follow their moving branches.
        FetchContent_Declare(
            clap_juce_extensions
            GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
            GIT_TAG c1a5ad025f95d01e03267857fa8276ebeed16500
            GIT_SUBMODULES clap-libs/clap clap-libs/clap-helpers
            GIT_SUBMODULES_RECURSE TRUE)
        FetchContent_MakeAvailable(clap_juce_extensions)
    endif()

    if(APPLE)
        set(YOUKNOW_PLUGIN_FORMATS VST3 AU Standalone)
    else()
        set(YOUKNOW_PLUGIN_FORMATS VST3 Standalone)
    endif()

    juce_add_plugin(YouKnow
        VERSION ${PROJECT_VERSION}
        BUILD_VERSION ${YOUKNOW_BUILD_NUMBER}
        COMPANY_NAME "Protocodus"
        COMPANY_WEBSITE "https://protocodus.cz"
        COMPANY_EMAIL "protocodus@proton.me"
        COMPANY_COPYRIGHT "Copyright (c) 2026 Protocodus"
        BUNDLE_ID "cz.protocodus.youknow"
        ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Assets/youknow-icon.png"
        PLUGIN_MANUFACTURER_CODE Ykno
        PLUGIN_CODE Yk06
        PRODUCT_NAME "YouKnow"
        DESCRIPTION "YouKnow circuit-modelled six-voice DCO polysynth"
        FORMATS ${YOUKNOW_PLUGIN_FORMATS}
        VST3_CATEGORIES Instrument Synth
        AU_MAIN_TYPE kAudioUnitType_MusicDevice
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        # Patch export is an explicit .syx file operation in v1. The synth does
        # not expose a dormant MIDI-output bus to hosts.
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS TRUE
        AU_SANDBOX_SAFE TRUE
        COPY_PLUGIN_AFTER_BUILD FALSE)

    if(YOUKNOW_BUILD_CLAP)
        clap_juce_extensions_plugin(TARGET YouKnow
            CLAP_ID "cz.protocodus.youknow"
            CLAP_FEATURES instrument synthesizer)
    endif()

    # JUCE starts every wrapper from the shared BUNDLE_ID above. Give each
    # distinct macOS bundle its own identifier while keeping the shared base ID
    # in JucePlugin_CFBundleIdentifier, so AU/VST3 plug-in identity is unchanged.
    if(APPLE)
        function(youknow_set_wrapper_bundle_identifier target identifier)
            get_target_property(info_plist "${target}" MACOSX_BUNDLE_INFO_PLIST)
            if(NOT info_plist OR info_plist MATCHES "-NOTFOUND$")
                message(FATAL_ERROR "No generated Info.plist for ${target}")
            endif()

            execute_process(
                COMMAND /usr/libexec/PlistBuddy -c
                    "Set :CFBundleIdentifier ${identifier}" "${info_plist}"
                COMMAND_ERROR_IS_FATAL ANY)
            set_target_properties("${target}" PROPERTIES
                XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${identifier}")
        endfunction()

        youknow_set_wrapper_bundle_identifier(YouKnow_Standalone
            cz.protocodus.youknow)
        youknow_set_wrapper_bundle_identifier(YouKnow_AU
            cz.protocodus.youknow.au)
        youknow_set_wrapper_bundle_identifier(YouKnow_VST3
            cz.protocodus.youknow.vst3)

        if(YOUKNOW_BUILD_CLAP)
            # The CLAP wrapper supplies a CMake plist template, unlike JUCE's
            # already-generated plists. Copy it before adding our metadata so
            # the fetched dependency is never modified in place.
            get_target_property(clap_info_plist YouKnow_CLAP
                MACOSX_BUNDLE_INFO_PLIST)
            set(youknow_clap_info_plist
                "${CMAKE_CURRENT_BINARY_DIR}/YouKnow-CLAP-Info.plist.in")
            configure_file("${clap_info_plist}" "${youknow_clap_info_plist}" COPYONLY)
            execute_process(
                COMMAND /usr/libexec/PlistBuddy -c
                    "Add :CFBundleDisplayName string YouKnow" "${youknow_clap_info_plist}"
                COMMAND_ERROR_IS_FATAL ANY)
            set_target_properties(YouKnow_CLAP PROPERTIES
                MACOSX_BUNDLE_INFO_PLIST "${youknow_clap_info_plist}"
                MACOSX_BUNDLE_GUI_IDENTIFIER "cz.protocodus.youknow.clap"
                MACOSX_BUNDLE_BUNDLE_VERSION "${YOUKNOW_BUILD_NUMBER}"
                MACOSX_BUNDLE_COPYRIGHT "Copyright (c) 2026 Protocodus")
            youknow_set_wrapper_bundle_identifier(YouKnow_CLAP
                cz.protocodus.youknow.clap)
        endif()
    endif()

    juce_generate_juce_header(YouKnow)

    juce_add_binary_data(YouKnowAssets
        SOURCES Assets/used-charcoal-plastic.png)

    target_sources(YouKnow PRIVATE
        Source/PluginProcessor.cpp
        Source/PluginProcessor.h
        Source/PluginEditor.cpp
        Source/PluginEditor.h)

    target_link_libraries(YouKnow
        PRIVATE
            YouKnowDSP
            YouKnowAssets
            juce::juce_audio_utils
            juce::juce_dsp
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_lto_flags
            juce::juce_recommended_warning_flags)

    target_compile_definitions(YouKnow
        PUBLIC
            YOUKNOW_DISPLAY_VERSION="${YOUKNOW_DISPLAY_VERSION}"
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_VST3_CAN_REPLACE_VST2=0)

    if(YOUKNOW_ENABLE_RELEASE_IPO)
        set(youknow_ipo_targets YouKnow YouKnowAssets YouKnow_Standalone YouKnow_VST3)
        if(APPLE)
            list(APPEND youknow_ipo_targets YouKnow_AU)
        endif()
        if(YOUKNOW_BUILD_CLAP)
            list(APPEND youknow_ipo_targets YouKnow_CLAP)
        endif()
        foreach(target IN LISTS youknow_ipo_targets)
            if(TARGET "${target}")
                set_target_properties("${target}" PROPERTIES
                    INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
            endif()
        endforeach()
    endif()
endif()

# The README's demos and the local listening renders come from these tools,
# through the same JUCE-free engine the plug-in uses, so they cannot drift
# away from what YouKnow actually produces. They are built by default,
# including on Linux CI, so they cannot rot unnoticed.
option(YOUKNOW_BUILD_TOOLS "Build the JUCE-free audio render/audit tools" ON)

if(YOUKNOW_BUILD_TOOLS)
    find_package(Threads REQUIRED)

    add_executable(YouKnowHighPassSwitchAudit Tools/AuditHighPassSwitch.cpp)
    target_link_libraries(YouKnowHighPassSwitchAudit PRIVATE YouKnowDSP)
    target_compile_features(YouKnowHighPassSwitchAudit PRIVATE cxx_std_20)
    if(BUILD_TESTING)
        add_test(NAME YouKnow.HighPassSwitch COMMAND YouKnowHighPassSwitchAudit --self-test)
        set_tests_properties(YouKnow.HighPassSwitch PROPERTIES TIMEOUT 60)
    endif()

    add_executable(YouKnowDcoFirmwareTimingAudit Tools/AuditDcoFirmwareTiming.cpp)
    target_link_libraries(YouKnowDcoFirmwareTimingAudit PRIVATE YouKnowDSP)
    target_compile_features(YouKnowDcoFirmwareTimingAudit PRIVATE cxx_std_20)

    # Reusable cross-revision fixtures: raw product audio and complete
    # firmware event/state ledgers. These run only when explicitly invoked.
    add_executable(YouKnowRenderProductValidation Tools/RenderProductValidation.cpp)
    target_link_libraries(YouKnowRenderProductValidation PRIVATE YouKnowDSP)
    target_compile_features(YouKnowRenderProductValidation PRIVATE cxx_std_20)

    add_executable(YouKnowRenderFidelityQuickWins Tools/RenderFidelityQuickWins.cpp)
    target_link_libraries(YouKnowRenderFidelityQuickWins PRIVATE YouKnowDSP)
    target_compile_features(YouKnowRenderFidelityQuickWins PRIVATE cxx_std_20)

    add_executable(YouKnowRenderAudibleRealism Tools/RenderAudibleRealism.cpp)
    target_link_libraries(YouKnowRenderAudibleRealism PRIVATE YouKnowDSP)
    target_compile_features(YouKnowRenderAudibleRealism PRIVATE cxx_std_20)
    target_compile_definitions(YouKnowRenderAudibleRealism PRIVATE
        YOUKNOW_AUDIBLE_REALISM_R2=1 YOUKNOW_AUDIBLE_REALISM_VARIANT=4)
    # These explicit selectors keep isolated auditions isolated after product
    # promotion; variant0 also verifies parity with an unchanged shipping build.
    foreach(variant RANGE 0 3)
        add_executable(YouKnowRenderAudibleRealism${variant} Tools/RenderAudibleRealism.cpp)
        target_link_libraries(YouKnowRenderAudibleRealism${variant} PRIVATE YouKnowDSP)
        target_compile_features(YouKnowRenderAudibleRealism${variant} PRIVATE cxx_std_20)
        target_compile_definitions(YouKnowRenderAudibleRealism${variant} PRIVATE
            YOUKNOW_AUDIBLE_REALISM_R2=1 YOUKNOW_AUDIBLE_REALISM_VARIANT=${variant})
    endforeach()

    add_executable(YouKnowAuditSchedulerLedger Tools/AuditSchedulerLedger.cpp)
    target_link_libraries(YouKnowAuditSchedulerLedger PRIVATE YouKnowDSP)
    target_compile_features(YouKnowAuditSchedulerLedger PRIVATE cxx_std_20)

    add_executable(YouKnowRenderDemos Tools/RenderDemos.cpp Tools/DemoPanels.h)
    target_link_libraries(YouKnowRenderDemos PRIVATE YouKnowDSP)
    target_include_directories(YouKnowRenderDemos PRIVATE Tools)
    target_compile_features(YouKnowRenderDemos PRIVATE cxx_std_20)

    add_executable(YouKnowRenderComposition Tools/RenderComposition.cpp)
    target_link_libraries(YouKnowRenderComposition PRIVATE YouKnowDSP Threads::Threads)
    target_compile_features(YouKnowRenderComposition PRIVATE cxx_std_20)

    add_executable(YouKnowRenderShowcase Tools/RenderShowcase.cpp)
    target_link_libraries(YouKnowRenderShowcase PRIVATE YouKnowDSP Threads::Threads)
    target_compile_features(YouKnowRenderShowcase PRIVATE cxx_std_20)

    # The shared preset demo renderer (README G3, G3d): one WAV per phrase in
    # Docs/audio/midi, and with --more per phrase in Docs/audio/midi/more. The
    # main build runs it; YouKnow.AudioDemos checks it.
    add_executable(RenderYouKnowPresetDemos
        Tools/RenderPresetDemos.cpp
        Tools/DemoPanels.h
        Tools/PresetDemoRenderer.h
        Tools/PresetScores.h)
    target_link_libraries(RenderYouKnowPresetDemos PRIVATE YouKnowDSP Threads::Threads)
    target_include_directories(RenderYouKnowPresetDemos PRIVATE Tools)
    target_compile_features(RenderYouKnowPresetDemos PRIVATE cxx_std_20)

    add_executable(YouKnowRenderOriginalPresets Tools/RenderOriginalPresets.cpp)
    target_link_libraries(YouKnowRenderOriginalPresets PRIVATE YouKnowDSP)
    target_include_directories(YouKnowRenderOriginalPresets PRIVATE Tools)
    target_compile_features(YouKnowRenderOriginalPresets PRIVATE cxx_std_20)

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        # Explicit generation keeps the high-quality original collection out
        # of ordinary builds and out of the checkout: it is local listening
        # material. The script additionally requires NumPy/FFmpeg.
        add_custom_target(YouKnowRebuildOriginalPresetDemos
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/Tools/MakeOriginalPresetDemos.py"
                    --renderer "$<TARGET_FILE:YouKnowRenderOriginalPresets>"
                    --output "${CMAKE_CURRENT_BINARY_DIR}/listening/youknow-originals"
                    --scratch "${CMAKE_CURRENT_BINARY_DIR}/original-preset-demos"
                    --jobs 2
            DEPENDS YouKnowRenderOriginalPresets
            COMMENT "Rendering original preset performances and listening page"
            USES_TERMINAL)
    endif()

    # The technique takes, showcases and composition are local listening
    # material, rendered on request into the build tree and never committed
    # (README G3d).
    add_custom_target(YouKnowRenderListening
        COMMAND YouKnowRenderDemos "${CMAKE_CURRENT_BINARY_DIR}/listening"
        COMMAND YouKnowRenderComposition "${CMAKE_CURRENT_BINARY_DIR}/listening"
        COMMAND YouKnowRenderShowcase "${CMAKE_CURRENT_BINARY_DIR}/listening"
        DEPENDS YouKnowRenderDemos YouKnowRenderComposition YouKnowRenderShowcase
        COMMENT "Rendering the technique takes, showcases and composition into listening/"
        USES_TERMINAL)

    add_executable(YouKnowMeasureChorusSupport Tools/MeasureChorusSupport.cpp)
    target_link_libraries(YouKnowMeasureChorusSupport PRIVATE YouKnowDSP)
    target_compile_features(YouKnowMeasureChorusSupport PRIVATE cxx_std_20)

    add_executable(YouKnowChorusNoiseAudit Tools/AuditChorusNoise.cpp)
    target_link_libraries(YouKnowChorusNoiseAudit PRIVATE YouKnowDSP)
    target_compile_features(YouKnowChorusNoiseAudit PRIVATE cxx_std_20)

    # Circuit comparison renders identify the exact DSP sources used to
    # compile them. Hash at build time only when this offline tool is built
    # instead of forcing a CMake reconfigure on every DSP source edit.
    set(YOUKNOW_DSP_FINGERPRINT_FILES
        ${YOUKNOW_DSP_SOURCES}
        ${YOUKNOW_DSP_HEADERS})
    string(JOIN "|" YOUKNOW_DSP_FINGERPRINT_JOINED ${YOUKNOW_DSP_FINGERPRINT_FILES})
    set(YOUKNOW_DSP_FINGERPRINT_PATHS "")
    foreach(source IN LISTS YOUKNOW_DSP_FINGERPRINT_FILES)
        list(APPEND YOUKNOW_DSP_FINGERPRINT_PATHS
            "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
    endforeach()
    set(YOUKNOW_DSP_SOURCE_HASH_HEADER
        "${CMAKE_CURRENT_BINARY_DIR}/generated/YouKnowDspSourceHash.h")
    add_custom_command(
        OUTPUT "${YOUKNOW_DSP_SOURCE_HASH_HEADER}"
        COMMAND ${CMAKE_COMMAND}
            "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
            "-DOUTPUT_HEADER=${YOUKNOW_DSP_SOURCE_HASH_HEADER}"
            "-DFILES=${YOUKNOW_DSP_FINGERPRINT_JOINED}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/Tools/WriteDspSourceHash.cmake"
        DEPENDS ${YOUKNOW_DSP_FINGERPRINT_PATHS}
                "${CMAKE_CURRENT_SOURCE_DIR}/Tools/WriteDspSourceHash.cmake"
        COMMENT "Hashing DSP sources for YouKnowRenderOscillatorEnvelopeCircuits"
        VERBATIM)

    add_executable(YouKnowRenderPresetScore Tools/RenderPresetScore.cpp)
    target_link_libraries(YouKnowRenderPresetScore
        PRIVATE YouKnowDSP Threads::Threads)
    target_compile_features(YouKnowRenderPresetScore PRIVATE cxx_std_20)

    add_executable(YouKnowRenderControlDacProbe Tools/RenderControlDacProbe.cpp)
    target_link_libraries(YouKnowRenderControlDacProbe PRIVATE YouKnowDSP)
    target_compile_features(YouKnowRenderControlDacProbe PRIVATE cxx_std_20)

    add_executable(YouKnowRenderOscillatorEnvelopeCircuits
        Tools/RenderOscillatorEnvelopeCircuits.cpp
        "${YOUKNOW_DSP_SOURCE_HASH_HEADER}")
    target_link_libraries(YouKnowRenderOscillatorEnvelopeCircuits PRIVATE YouKnowDSP)
    target_include_directories(YouKnowRenderOscillatorEnvelopeCircuits PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_features(YouKnowRenderOscillatorEnvelopeCircuits PRIVATE cxx_std_20)

    add_executable(YouKnowMakeCalibrationTakes Tools/MakeCalibrationTakes.cpp)
    target_link_libraries(YouKnowMakeCalibrationTakes
        PRIVATE YouKnowDSP Threads::Threads)
    target_compile_features(YouKnowMakeCalibrationTakes PRIVATE cxx_std_20)

    add_executable(YouKnowRenderCalibrationEvents Tools/RenderCalibrationEvents.cpp)
    target_link_libraries(YouKnowRenderCalibrationEvents PRIVATE YouKnowDSP)
    target_compile_features(YouKnowRenderCalibrationEvents PRIVATE cxx_std_20)

    add_executable(YouKnowAuditFactoryPresets Tools/AuditFactoryPresets.cpp)
    target_link_libraries(YouKnowAuditFactoryPresets
        PRIVATE YouKnowDSP Threads::Threads)
    target_compile_features(YouKnowAuditFactoryPresets PRIVATE cxx_std_20)
    target_compile_definitions(YouKnowAuditFactoryPresets PRIVATE
        "YOUKNOW_FACTORY_AUDIT_DEFAULT_OUTPUT=\"${CMAKE_CURRENT_SOURCE_DIR}/Docs/audio/factory-presets\"")

    add_executable(YouKnowCalibratePresets Tools/CalibratePresets.cpp)
    target_link_libraries(YouKnowCalibratePresets PRIVATE YouKnowDSP Threads::Threads)
    target_compile_features(YouKnowCalibratePresets PRIVATE cxx_std_20)

    # Oversampling research has two deliberately separate builds. The normal
    # executable links the exact shipping DSP for uninstrumented CPU timing.
    # The work executable links only the engine/chorus translation units built
    # with semantic counters; the shipping library contains no counter branch.
    add_executable(YouKnowOversamplingAudit
        Tools/AuditOversamplingDomains.cpp
        Tools/OversamplingAuditSupport.h)
    target_link_libraries(YouKnowOversamplingAudit PRIVATE YouKnowDSP)
    target_include_directories(YouKnowOversamplingAudit
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Tools")
    target_compile_features(YouKnowOversamplingAudit PRIVATE cxx_std_20)

    add_library(YouKnowDSPWorkAudit STATIC
        ${YOUKNOW_DSP_SOURCES}
        Source/DSP/YouKnowEngine.h
        Source/DSP/YouKnowChorus.h
        Tools/OversamplingAuditSupport.h)
    target_include_directories(YouKnowDSPWorkAudit
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Source"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Tools")
    target_link_libraries(YouKnowDSPWorkAudit PUBLIC Protocodus::DSP)
    target_compile_features(YouKnowDSPWorkAudit PUBLIC cxx_std_20)
    target_compile_definitions(YouKnowDSPWorkAudit
        PRIVATE YOUKNOW_WORK_AUDIT=1)
    set_target_properties(YouKnowDSPWorkAudit PROPERTIES
        POSITION_INDEPENDENT_CODE ON)

    add_executable(YouKnowOversamplingWorkAudit
        Tools/AuditOversamplingDomains.cpp
        Tools/OversamplingAuditSupport.h)
    target_link_libraries(YouKnowOversamplingWorkAudit
        PRIVATE YouKnowDSPWorkAudit)
    target_include_directories(YouKnowOversamplingWorkAudit
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Tools")
    target_compile_features(YouKnowOversamplingWorkAudit PRIVATE cxx_std_20)
    target_compile_definitions(YouKnowOversamplingWorkAudit
        PRIVATE YOUKNOW_WORK_AUDIT=1)

    # Common-host numerical-quality audits are deliberately separate from the
    # work counters above.  Each executable links the untouched shipping DSP
    # and defines only an executable-local friend probe.  Analytic DCO/scan,
    # RK4 VCF and closed-form component/transfer-pole/zero-order-hold BBD
    # references decide whether 1x/2x/4x domain renders are admissible at the
    # same 44.1/48 kHz output boundary.
    add_executable(YouKnowDcoScanQualityAudit
        Tools/AuditDcoScanQuality.cpp
        Tools/OversamplingQualitySupport.h)
    target_link_libraries(YouKnowDcoScanQualityAudit PRIVATE YouKnowDSP)
    target_include_directories(YouKnowDcoScanQualityAudit
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Tools")
    target_compile_features(YouKnowDcoScanQualityAudit PRIVATE cxx_std_20)

    add_executable(YouKnowVcfBbdQualityAudit
        Tools/AuditVcfBbdQuality.cpp
        Tools/OversamplingQualitySupport.h)
    target_link_libraries(YouKnowVcfBbdQualityAudit PRIVATE YouKnowDSP)
    target_include_directories(YouKnowVcfBbdQualityAudit
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Tools")
    target_compile_features(YouKnowVcfBbdQualityAudit PRIVATE cxx_std_20)

    # The static, single-BBD-line oracle above deliberately uses a low-drive
    # regime that effectively linearises the fitted transfer, and omits the
    # LFO, second line, stereo mix and seeded line noise.  This companion drives
    # the public Chorus::process path through the actual production rate selector
    # and judges those combined mechanisms against an executable-local
    # continuous/event reference.
    add_executable(YouKnowBbdDynamicQualityAudit
        Tools/AuditBbdDynamicQuality.cpp
        Tools/OversamplingQualitySupport.h)
    target_link_libraries(YouKnowBbdDynamicQualityAudit
        PRIVATE YouKnowDSP)
    target_include_directories(YouKnowBbdDynamicQualityAudit
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Tools")
    target_compile_features(YouKnowBbdDynamicQualityAudit PRIVATE cxx_std_20)

    # The static common-host audit above deliberately holds VCF controls and
    # Unit Character nominal.  This companion exercises the physical
    # time-varying equations: the normalized 23-write converter schedule,
    # continuous hold trajectories and all six voice-card profiles are judged
    # against an executable-local double RK64/RK128 oracle.
    add_executable(YouKnowVcfDynamicQualityAudit
        Tools/AuditVcfDynamicQuality.cpp)
    target_link_libraries(YouKnowVcfDynamicQualityAudit
        PRIVATE YouKnowDSP)
    target_compile_features(YouKnowVcfDynamicQualityAudit PRIVATE cxx_std_20)

    # Independent continuous-time qualification for the non-filter passive
    # converter holds.  The executable-local friend probe drives the actual
    # process scheduler; separately written long-double one/two-pole oracles
    # decide the Voice VCA, common VCA, SUB and PWM states.
    add_executable(YouKnowPassiveHoldTimingAudit
        Tools/AuditPassiveHoldTiming.cpp)
    target_link_libraries(YouKnowPassiveHoldTimingAudit
        PRIVATE YouKnowDSP)
    target_compile_features(YouKnowPassiveHoldTimingAudit PRIVATE cxx_std_20)

    # Independent nominal-component MNA qualification for C14 and the shared
    # four-position HPF.  The audit covers fixed-mode transfer and the existing
    # C14 state continuity, but intentionally makes no CMOS switch-click claim.
    add_executable(YouKnowHighPassNetworkAudit
        Tools/AuditHighPassNetwork.cpp)
    target_link_libraries(YouKnowHighPassNetworkAudit
        PRIVATE YouKnowDSP)
    target_compile_features(YouKnowHighPassNetworkAudit PRIVATE cxx_std_20)

    # Independent numerical qualification for the shared main-noise support
    # circuit. The physical C41/R79 corner is re-derived locally, while the
    # actual production updater and hidden filter states are probed across the
    # supported low-rate endpoint and ordinary selector grids.
    add_executable(YouKnowNoiseSourceQualityAudit
        Tools/AuditNoiseSourceQuality.cpp)
    target_link_libraries(YouKnowNoiseSourceQualityAudit
        PRIVATE YouKnowDSP)
    target_compile_features(YouKnowNoiseSourceQualityAudit PRIVATE cxx_std_20)

    add_executable(YouKnowCoupledMixerAudit Tools/AuditCoupledMixer.cpp)
    target_link_libraries(YouKnowCoupledMixerAudit PRIVATE YouKnowDSP)
    target_compile_features(YouKnowCoupledMixerAudit PRIVATE cxx_std_20)
    if(BUILD_TESTING)
        add_test(NAME YouKnow.CoupledMixer COMMAND YouKnowCoupledMixerAudit --self-test)
    endif()

    if(MSVC)
        target_compile_options(YouKnowRenderProductValidation PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowAuditSchedulerLedger PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowRenderDemos PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowRenderComposition PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowRenderShowcase PRIVATE /W4 /permissive-)
        target_compile_options(RenderYouKnowPresetDemos PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowRenderOriginalPresets PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowAuditFactoryPresets PRIVATE
            /W4 /permissive-)
        target_compile_options(YouKnowCalibratePresets PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowOversamplingAudit
            PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowDSPWorkAudit
            PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowOversamplingWorkAudit
            PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowDcoScanQualityAudit
            PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowVcfBbdQualityAudit
            PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowBbdDynamicQualityAudit
            PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowVcfDynamicQualityAudit
            PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowPassiveHoldTimingAudit
            PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowHighPassNetworkAudit
            PRIVATE /W4 /permissive-)
        target_compile_options(YouKnowNoiseSourceQualityAudit
            PRIVATE /W4 /permissive-)
    else()
        target_compile_options(YouKnowRenderProductValidation PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowAuditSchedulerLedger PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowRenderDemos PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowRenderComposition PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowRenderShowcase PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowRenderOriginalPresets PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowAuditFactoryPresets PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowCalibratePresets PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowOversamplingAudit PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowDSPWorkAudit PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowOversamplingWorkAudit PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowDcoScanQualityAudit PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowVcfBbdQualityAudit PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowBbdDynamicQualityAudit PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowVcfDynamicQualityAudit PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowPassiveHoldTimingAudit PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowHighPassNetworkAudit PRIVATE
            -Wall -Wextra -Wpedantic)
        target_compile_options(YouKnowNoiseSourceQualityAudit PRIVATE
            -Wall -Wextra -Wpedantic)
    endif()
endif()

if(BUILD_TESTING)
    # Exercise the same host API in both native and restricted C++17 builds.
    # Panel/preset translation belongs to the plugin, not the embedded engine.
    set(YOUKNOW_EMBEDDED_DSP_SOURCES ${YOUKNOW_DSP_SOURCES})
    list(REMOVE_ITEM YOUKNOW_EMBEDDED_DSP_SOURCES
        Source/DSP/YouKnowPanel.cpp Source/DSP/YouKnowPresets.cpp)
    add_library(YouKnowDSPCxx17 STATIC ${YOUKNOW_EMBEDDED_DSP_SOURCES})
    target_include_directories(YouKnowDSPCxx17 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Source")
    target_link_libraries(YouKnowDSPCxx17 PUBLIC Protocodus::DSP)
    target_compile_definitions(YouKnowDSPCxx17 PUBLIC YOUKNOW_EMBEDDED_TARGET=1)
    set_target_properties(YouKnowDSPCxx17 PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF)
    if(NOT MSVC)
        target_compile_options(YouKnowDSPCxx17 PRIVATE
            -Wall -Wextra -Wpedantic -Werror -fno-builtin -fno-exceptions -fno-rtti)
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(YouKnowDSPCxx17 PRIVATE
                -fnew-alignment=8 -fno-aligned-allocation -Wover-aligned)
        endif()
    else()
        # MSVC's legacy C++17 lambda processor rejects constexpr locals used as
        # constants inside lambdas; its C++20 mode already uses the conforming one.
        target_compile_options(YouKnowDSPCxx17 PUBLIC /Zc:lambda)
    endif()
    if(CMAKE_GENERATOR_INSTANCE)
        set(YOUKNOW_CLANG_HINTS
            "${CMAKE_GENERATOR_INSTANCE}/VC/Tools/Llvm/x64/bin"
            "${CMAKE_GENERATOR_INSTANCE}/VC/Tools/Llvm/bin")
    endif()
    find_program(YOUKNOW_CLANGXX NAMES clang++ HINTS ${YOUKNOW_CLANG_HINTS})
    if(YOUKNOW_CLANGXX)
        set(YOUKNOW_STL_MISMATCH "")
        if(WIN32)
            set(YOUKNOW_STL_MISMATCH -D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH)
        endif()
        set(YOUKNOW_EMBEDDED_DSP_FILES "")
        foreach(source IN LISTS YOUKNOW_EMBEDDED_DSP_SOURCES)
            list(APPEND YOUKNOW_EMBEDDED_DSP_FILES
                "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
        endforeach()
        add_test(NAME YouKnow.NoLoadTimeGlobals
                 COMMAND ${YOUKNOW_CLANGXX} -std=c++17 -fsyntax-only -fno-builtin -fno-exceptions -fno-rtti
                         -Wall -Wextra -Wpedantic -Werror -Wglobal-constructors -Wexit-time-destructors
                         -DYOUKNOW_EMBEDDED_TARGET=1 ${YOUKNOW_STL_MISMATCH}
                         -I${CMAKE_CURRENT_SOURCE_DIR}/Source
                         -I${CMAKE_CURRENT_SOURCE_DIR}/External/ProtocodusDSP/Source
                         ${YOUKNOW_EMBEDDED_DSP_FILES})
    endif()
    add_executable(YouKnowEngineRegressionTests Tests/YouKnowEngineRegressionTests.cpp)
    target_link_libraries(YouKnowEngineRegressionTests PRIVATE YouKnowDSPCxx17)
    set_target_properties(YouKnowEngineRegressionTests PROPERTIES CXX_STANDARD 17)
    add_test(NAME YouKnow.EngineRegression COMMAND YouKnowEngineRegressionTests)
    set_tests_properties(YouKnow.EngineRegression PROPERTIES TIMEOUT 120)
    add_executable(YouKnowHostAdapterTests Tests/YouKnowHostAdapterTests.cpp)
    target_link_libraries(YouKnowHostAdapterTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.HostAdapter COMMAND YouKnowHostAdapterTests)
    add_executable(YouKnowEmbeddedHostAdapterTests Tests/YouKnowHostAdapterTests.cpp)
    target_link_libraries(YouKnowEmbeddedHostAdapterTests PRIVATE YouKnowDSPCxx17)
    set_target_properties(YouKnowEmbeddedHostAdapterTests PROPERTIES CXX_STANDARD 17)
    add_test(NAME YouKnow.EmbeddedHostAdapter COMMAND YouKnowEmbeddedHostAdapterTests)
    set_tests_properties(YouKnow.HostAdapter YouKnow.EmbeddedHostAdapter PROPERTIES TIMEOUT 60)

    add_executable(YouKnowUnisonHardwareTests Tests/YouKnowUnisonHardwareTests.cpp)
    target_link_libraries(YouKnowUnisonHardwareTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.UnisonHardware COMMAND YouKnowUnisonHardwareTests)
    add_executable(YouKnowEmbeddedUnisonHardwareTests Tests/YouKnowUnisonHardwareTests.cpp)
    target_link_libraries(YouKnowEmbeddedUnisonHardwareTests PRIVATE YouKnowDSPCxx17)
    set_target_properties(YouKnowEmbeddedUnisonHardwareTests PROPERTIES CXX_STANDARD 17)
    add_test(NAME YouKnow.EmbeddedUnisonHardware COMMAND YouKnowEmbeddedUnisonHardwareTests)
    set_tests_properties(YouKnow.UnisonHardware YouKnow.EmbeddedUnisonHardware PROPERTIES TIMEOUT 60)

    add_executable(YouKnowUnisonOutputTests Tests/YouKnowUnisonOutputTests.cpp)
    target_link_libraries(YouKnowUnisonOutputTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.UnisonOutput COMMAND YouKnowUnisonOutputTests)
    add_executable(YouKnowEmbeddedUnisonOutputTests Tests/YouKnowUnisonOutputTests.cpp)
    target_link_libraries(YouKnowEmbeddedUnisonOutputTests PRIVATE YouKnowDSPCxx17)
    set_target_properties(YouKnowEmbeddedUnisonOutputTests PROPERTIES CXX_STANDARD 17)
    add_test(NAME YouKnow.EmbeddedUnisonOutput COMMAND YouKnowEmbeddedUnisonOutputTests)
    set_tests_properties(YouKnow.UnisonOutput YouKnow.EmbeddedUnisonOutput PROPERTIES TIMEOUT 60)

    add_executable(YouKnowVoiceResidualTests Tests/YouKnowVoiceResidualTests.cpp)
    target_link_libraries(YouKnowVoiceResidualTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.VoiceResidual COMMAND YouKnowVoiceResidualTests)
    add_executable(YouKnowEmbeddedVoiceResidualTests Tests/YouKnowVoiceResidualTests.cpp)
    target_link_libraries(YouKnowEmbeddedVoiceResidualTests PRIVATE YouKnowDSPCxx17)
    set_target_properties(YouKnowEmbeddedVoiceResidualTests PROPERTIES CXX_STANDARD 17)
    add_test(NAME YouKnow.EmbeddedVoiceResidual COMMAND YouKnowEmbeddedVoiceResidualTests)
    set_tests_properties(YouKnow.VoiceResidual YouKnow.EmbeddedVoiceResidual PROPERTIES TIMEOUT 60)

    if(YOUKNOW_REQUIRE_PYTHON_TESTS)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
    else()
        find_package(Python3 QUIET COMPONENTS Interpreter)
    endif()
    if(Python3_Interpreter_FOUND AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
        add_test(NAME YouKnow.DspPortability
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/Tools/CheckDspPortability.py"
                --cxx "${CMAKE_CXX_COMPILER}")
        set_tests_properties(YouKnow.DspPortability PROPERTIES TIMEOUT 180)
    endif()
    if(Python3_Interpreter_FOUND)
        add_test(NAME YouKnow.ControlDacTiming
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/Tools/AuditControlDacTiming.py" --self-test)
        add_test(NAME YouKnow.ResonatorProxy
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/Tools/AnalyzeResonatorProxy.py" --self-test)
        add_test(NAME YouKnow.DemoMidiSources
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/Tools/write_preset_midi.py" --check)
    endif()

    add_executable(YouKnowChorusInputLoadingTests Tests/YouKnowChorusInputLoadingTests.cpp)
    target_link_libraries(YouKnowChorusInputLoadingTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.ChorusInputLoading COMMAND YouKnowChorusInputLoadingTests)
    set_tests_properties(YouKnow.ChorusInputLoading PROPERTIES TIMEOUT 60)

    add_executable(YouKnowChorusFollowerTests Tests/YouKnowChorusFollowerTests.cpp)
    target_link_libraries(YouKnowChorusFollowerTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowChorusFollowerTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.ChorusFollower COMMAND YouKnowChorusFollowerTests)
    set_tests_properties(YouKnow.ChorusFollower PROPERTIES TIMEOUT 120)

    add_executable(YouKnowChorusNonlinearTests Tests/YouKnowChorusNonlinearTests.cpp)
    target_link_libraries(YouKnowChorusNonlinearTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowChorusNonlinearTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.ChorusNonlinear COMMAND YouKnowChorusNonlinearTests)

    add_executable(YouKnowChorusHardwareEvidenceTests
        Tests/YouKnowChorusHardwareEvidenceTests.cpp)
    target_link_libraries(YouKnowChorusHardwareEvidenceTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowChorusHardwareEvidenceTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.ChorusHardwareEvidence COMMAND YouKnowChorusHardwareEvidenceTests)

    add_executable(YouKnowCoupledMixerJunctionTests Tests/YouKnowCoupledMixerJunctionTests.cpp)
    target_link_libraries(YouKnowCoupledMixerJunctionTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.CoupledMixerJunction COMMAND YouKnowCoupledMixerJunctionTests)
    add_executable(YouKnowCoupledMixerSwitchTests Tests/YouKnowCoupledMixerSwitchTests.cpp)
    target_link_libraries(YouKnowCoupledMixerSwitchTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.CoupledMixerSwitch COMMAND YouKnowCoupledMixerSwitchTests)
    set_tests_properties(YouKnow.CoupledMixerSwitch PROPERTIES TIMEOUT 180)
    set_tests_properties(YouKnow.ChorusNonlinear PROPERTIES TIMEOUT 180)

    add_executable(YouKnowChorusClockIntegrationTests Tests/YouKnowChorusClockIntegrationTests.cpp)
    target_link_libraries(YouKnowChorusClockIntegrationTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowChorusClockIntegrationTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.ChorusClockIntegration COMMAND YouKnowChorusClockIntegrationTests)
    set_tests_properties(YouKnow.ChorusClockIntegration PROPERTIES TIMEOUT 120)

    add_executable(YouKnowChorusHalfCycleTests Tests/YouKnowChorusHalfCycleTests.cpp)
    target_link_libraries(YouKnowChorusHalfCycleTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowChorusHalfCycleTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.ChorusHalfCycle COMMAND YouKnowChorusHalfCycleTests)
    set_tests_properties(YouKnow.ChorusHalfCycle PROPERTIES TIMEOUT 120)

    add_executable(YouKnowChorusDenseInputTests Tests/YouKnowChorusDenseInputTests.cpp)
    target_link_libraries(YouKnowChorusDenseInputTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowChorusDenseInputTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.ChorusDenseInput COMMAND YouKnowChorusDenseInputTests)
    set_tests_properties(YouKnow.ChorusDenseInput PROPERTIES TIMEOUT 180)

    add_executable(YouKnowChorusOutputRecoveryTests Tests/YouKnowChorusOutputRecoveryTests.cpp)
    target_link_libraries(YouKnowChorusOutputRecoveryTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowChorusOutputRecoveryTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.ChorusOutputRecovery COMMAND YouKnowChorusOutputRecoveryTests)
    set_tests_properties(YouKnow.ChorusOutputRecovery PROPERTIES TIMEOUT 180)

    add_executable(YouKnowOutputJackTests Tests/YouKnowOutputJackTests.cpp)
    target_link_libraries(YouKnowOutputJackTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.OutputJack COMMAND YouKnowOutputJackTests)

    add_executable(YouKnowOutputTrimTests Tests/YouKnowOutputTrimTests.cpp)
    target_link_libraries(YouKnowOutputTrimTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowOutputTrimTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.OutputTrim COMMAND YouKnowOutputTrimTests)
    set_tests_properties(YouKnow.OutputTrim PROPERTIES TIMEOUT 60)

    add_executable(YouKnowSawCouplingTests Tests/YouKnowSawCouplingTests.cpp)
    target_link_libraries(YouKnowSawCouplingTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.SawCoupling COMMAND YouKnowSawCouplingTests)
    set_tests_properties(YouKnow.SawCoupling PROPERTIES TIMEOUT 60)

    add_executable(YouKnowOutputSummerMagnitudeTests
        Tests/YouKnowOutputSummerMagnitudeTests.cpp)
    target_link_libraries(YouKnowOutputSummerMagnitudeTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.OutputSummerMagnitude COMMAND YouKnowOutputSummerMagnitudeTests)
    set_tests_properties(YouKnow.OutputSummerMagnitude PROPERTIES TIMEOUT 60)

    add_executable(YouKnowOutputSummerMuteTests Tests/YouKnowOutputSummerMuteTests.cpp)
    target_link_libraries(YouKnowOutputSummerMuteTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.OutputSummerMute COMMAND YouKnowOutputSummerMuteTests)
    set_tests_properties(YouKnow.OutputSummerMute PROPERTIES TIMEOUT 60)
    add_executable(YouKnowChorusNoiseCacheTests Tests/YouKnowChorusNoiseCacheTests.cpp)
    target_link_libraries(YouKnowChorusNoiseCacheTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.ChorusNoiseCache COMMAND YouKnowChorusNoiseCacheTests)
    add_executable(YouKnowEmbeddedChorusNoiseCacheTests Tests/YouKnowChorusNoiseCacheTests.cpp)
    target_link_libraries(YouKnowEmbeddedChorusNoiseCacheTests PRIVATE YouKnowDSPCxx17)
    set_target_properties(YouKnowEmbeddedChorusNoiseCacheTests PROPERTIES CXX_STANDARD 17)
    add_test(NAME YouKnow.EmbeddedChorusNoiseCache COMMAND YouKnowEmbeddedChorusNoiseCacheTests)
    set_tests_properties(YouKnow.ChorusNoiseCache YouKnow.EmbeddedChorusNoiseCache PROPERTIES TIMEOUT 120)
    add_executable(YouKnowChorusBucketNoiseTests Tests/YouKnowChorusBucketNoiseTests.cpp)
    target_link_libraries(YouKnowChorusBucketNoiseTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.ChorusBucketNoise COMMAND YouKnowChorusBucketNoiseTests)
    set_tests_properties(YouKnow.ChorusBucketNoise PROPERTIES TIMEOUT 180)
    add_executable(YouKnowChorusFiniteMuteTests Tests/YouKnowChorusFiniteMuteTests.cpp)
    target_link_libraries(YouKnowChorusFiniteMuteTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.ChorusFiniteMute COMMAND YouKnowChorusFiniteMuteTests)
    set_tests_properties(YouKnow.ChorusFiniteMute PROPERTIES TIMEOUT 120)
    add_executable(YouKnowChorusLineTimingTests Tests/YouKnowChorusLineTimingTests.cpp)
    target_link_libraries(YouKnowChorusLineTimingTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.ChorusLineTiming COMMAND YouKnowChorusLineTimingTests)
    set_tests_properties(YouKnow.ChorusLineTiming PROPERTIES TIMEOUT 120)
    add_executable(YouKnowChorusWetSwitchTests Tests/YouKnowChorusWetSwitchTests.cpp)
    target_link_libraries(YouKnowChorusWetSwitchTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.ChorusWetSwitch COMMAND YouKnowChorusWetSwitchTests)
    set_tests_properties(YouKnow.ChorusWetSwitch PROPERTIES TIMEOUT 120)
    add_executable(YouKnowOutputSummerLegTests Tests/YouKnowOutputSummerLegTests.cpp)
    target_link_libraries(YouKnowOutputSummerLegTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.OutputSummerLegs COMMAND YouKnowOutputSummerLegTests)
    set_tests_properties(YouKnow.OutputSummerLegs PROPERTIES TIMEOUT 120)
    add_executable(YouKnowHighPassBoostPartsTests Tests/YouKnowHighPassBoostPartsTests.cpp)
    target_link_libraries(YouKnowHighPassBoostPartsTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.HighPassBoostParts COMMAND YouKnowHighPassBoostPartsTests)
    set_tests_properties(YouKnow.HighPassBoostParts PROPERTIES TIMEOUT 120)

    add_executable(YouKnowChorusTr5DriveTests Tests/YouKnowChorusTr5DriveTests.cpp)
    target_link_libraries(YouKnowChorusTr5DriveTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.ChorusTr5Drive COMMAND YouKnowChorusTr5DriveTests)
    set_tests_properties(YouKnow.ChorusTr5Drive PROPERTIES TIMEOUT 120)
    add_executable(YouKnowMainNoiseMagnitudeTests Tests/YouKnowMainNoiseMagnitudeTests.cpp)
    target_link_libraries(YouKnowMainNoiseMagnitudeTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.MainNoiseMagnitude COMMAND YouKnowMainNoiseMagnitudeTests)
    # The same contract against the C++17 embedded build the Rack compiles.
    add_executable(YouKnowEmbeddedMainNoiseMagnitudeTests Tests/YouKnowMainNoiseMagnitudeTests.cpp)
    target_link_libraries(YouKnowEmbeddedMainNoiseMagnitudeTests PRIVATE YouKnowDSPCxx17)
    set_target_properties(YouKnowEmbeddedMainNoiseMagnitudeTests PROPERTIES CXX_STANDARD 17)
    add_test(NAME YouKnow.EmbeddedMainNoiseMagnitude COMMAND YouKnowEmbeddedMainNoiseMagnitudeTests)
    set_tests_properties(YouKnow.MainNoiseMagnitude PROPERTIES TIMEOUT 60)

    add_executable(YouKnowNoiseJunctionTests Tests/YouKnowNoiseJunctionTests.cpp)
    target_link_libraries(YouKnowNoiseJunctionTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.NoiseJunction COMMAND YouKnowNoiseJunctionTests)
    set_tests_properties(YouKnow.NoiseJunction PROPERTIES TIMEOUT 60)
    add_executable(YouKnowResonanceJunctionTests Tests/YouKnowResonanceJunctionTests.cpp)
    target_link_libraries(YouKnowResonanceJunctionTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.ResonanceJunction COMMAND YouKnowResonanceJunctionTests)
    set_tests_properties(YouKnow.ResonanceJunction PROPERTIES TIMEOUT 90)
    add_executable(YouKnowOtaShotNoiseTests Tests/YouKnowOtaShotNoiseTests.cpp)
    target_link_libraries(YouKnowOtaShotNoiseTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.OtaShotNoise COMMAND YouKnowOtaShotNoiseTests)
    set_tests_properties(YouKnow.OtaShotNoise PROPERTIES TIMEOUT 180)

    add_executable(YouKnowBa662MirrorNoiseTests Tests/YouKnowBa662MirrorNoiseTests.cpp)
    target_link_libraries(YouKnowBa662MirrorNoiseTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.Ba662MirrorNoise COMMAND YouKnowBa662MirrorNoiseTests)
    set_tests_properties(YouKnow.Ba662MirrorNoise PROPERTIES TIMEOUT 180)

    add_executable(YouKnowBa662TailNoiseTests Tests/YouKnowBa662TailNoiseTests.cpp)
    target_link_libraries(YouKnowBa662TailNoiseTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.Ba662TailNoise COMMAND YouKnowBa662TailNoiseTests)
    set_tests_properties(YouKnow.Ba662TailNoise PROPERTIES TIMEOUT 180)
    add_executable(YouKnowVoiceVcaAntialiasTests Tests/YouKnowVoiceVcaAntialiasTests.cpp)
    target_link_libraries(YouKnowVoiceVcaAntialiasTests PRIVATE YouKnowDSP)
    # The independent scalar and batched FIR loops need one rounding policy
    # for bitwise arithmetic checks. Optional contraction can otherwise fuse
    # only one loop (AppleClang 17), changing a double callback drive by 1 ULP.
    # Keep this PRIVATE to the test; production DSP flags stay unchanged.
    # MSVC retains its existing precise policy; /fp:fast is not enabled here.
    if(CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
        target_compile_options(YouKnowVoiceVcaAntialiasTests PRIVATE -ffp-contract=off)
    endif()
    add_test(NAME YouKnow.VoiceVcaAntialias COMMAND YouKnowVoiceVcaAntialiasTests)
    set_tests_properties(YouKnow.VoiceVcaAntialias PROPERTIES TIMEOUT 180)
    add_executable(YouKnowVoiceRateIslandTests Tests/YouKnowVoiceRateIslandTests.cpp)
    target_link_libraries(YouKnowVoiceRateIslandTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.VoiceRateIsland COMMAND YouKnowVoiceRateIslandTests)
    add_executable(YouKnowCutoffReconstructionTests Tests/YouKnowCutoffReconstructionTests.cpp)
    target_link_libraries(YouKnowCutoffReconstructionTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.CutoffReconstruction COMMAND YouKnowCutoffReconstructionTests)
    set_tests_properties(YouKnow.CutoffReconstruction PROPERTIES TIMEOUT 120)
    add_executable(YouKnowVcaControlReconstructionTests Tests/YouKnowVcaControlReconstructionTests.cpp)
    target_link_libraries(YouKnowVcaControlReconstructionTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.VcaControlReconstruction COMMAND YouKnowVcaControlReconstructionTests)
    set_tests_properties(YouKnow.VcaControlReconstruction PROPERTIES TIMEOUT 180)
    add_executable(YouKnowFiniteTests Tests/YouKnowFiniteTests.cpp)
    target_link_libraries(YouKnowFiniteTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.Finite COMMAND YouKnowFiniteTests)
    add_executable(YouKnowAdversarialHardeningTests Tests/YouKnowAdversarialHardeningTests.cpp)
    target_link_libraries(YouKnowAdversarialHardeningTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.AdversarialHardening COMMAND YouKnowAdversarialHardeningTests)
    set_tests_properties(YouKnow.AdversarialHardening PROPERTIES TIMEOUT 90)
    add_executable(YouKnowEmbeddedFiniteTests Tests/YouKnowFiniteTests.cpp)
    target_link_libraries(YouKnowEmbeddedFiniteTests PRIVATE YouKnowDSPCxx17)
    set_target_properties(YouKnowEmbeddedFiniteTests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
    add_test(NAME YouKnow.EmbeddedFinite COMMAND YouKnowEmbeddedFiniteTests)
    set_tests_properties(YouKnow.Finite YouKnow.EmbeddedFinite PROPERTIES TIMEOUT 90)
    if(CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
        target_compile_options(YouKnowFiniteTests PRIVATE -fno-builtin)
        target_compile_options(YouKnowEmbeddedFiniteTests PRIVATE -fno-builtin)
    endif()
    add_executable(YouKnowChorusContinuousMuteTests Tests/YouKnowChorusContinuousMuteTests.cpp)
    target_link_libraries(YouKnowChorusContinuousMuteTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.ChorusContinuousMute COMMAND YouKnowChorusContinuousMuteTests)
    set_tests_properties(YouKnow.ChorusContinuousMute PROPERTIES TIMEOUT 120)
    add_executable(YouKnowCircuitRateTests Tests/YouKnowCircuitRateTests.cpp)
    target_link_libraries(YouKnowCircuitRateTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.CircuitRate COMMAND YouKnowCircuitRateTests)
    set_tests_properties(YouKnow.CircuitRate PROPERTIES TIMEOUT 180)
    add_executable(YouKnowIdleOutputTests Tests/YouKnowIdleOutputTests.cpp)
    target_link_libraries(YouKnowIdleOutputTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.IdleOutput COMMAND YouKnowIdleOutputTests)
    set_tests_properties(YouKnow.IdleOutput PROPERTIES TIMEOUT 180)

    add_executable(YouKnowPresetLevelMeterTests Tests/YouKnowPresetLevelMeterTests.cpp)
    target_include_directories(YouKnowPresetLevelMeterTests PRIVATE Tools)
    target_compile_features(YouKnowPresetLevelMeterTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.PresetLevelMeter COMMAND YouKnowPresetLevelMeterTests)
    set_tests_properties(YouKnow.PresetLevelMeter PROPERTIES TIMEOUT 60)
    set_tests_properties(YouKnow.VoiceRateIsland PROPERTIES TIMEOUT 180)
    add_executable(YouKnowOutputSummerAntialiasTests Tests/YouKnowOutputSummerAntialiasTests.cpp)
    target_link_libraries(YouKnowOutputSummerAntialiasTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.OutputSummerAntialias COMMAND YouKnowOutputSummerAntialiasTests)
    set_tests_properties(YouKnow.OutputSummerAntialias PROPERTIES TIMEOUT 180)
    add_executable(YouKnowChorusRateIslandTests Tests/YouKnowChorusRateIslandTests.cpp)
    target_link_libraries(YouKnowChorusRateIslandTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.ChorusRateIsland COMMAND YouKnowChorusRateIslandTests)
    set_tests_properties(YouKnow.ChorusRateIsland PROPERTIES TIMEOUT 180)
    set_tests_properties(YouKnow.OutputJack PROPERTIES TIMEOUT 60)

    add_executable(YouKnowHeadphoneOutputTests Tests/YouKnowHeadphoneOutputTests.cpp)
    target_link_libraries(YouKnowHeadphoneOutputTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowHeadphoneOutputTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.HeadphoneOutput COMMAND YouKnowHeadphoneOutputTests)
    set_tests_properties(YouKnow.HeadphoneOutput PROPERTIES TIMEOUT 60)

    add_executable(YouKnowOutputNetworkTests Tests/YouKnowOutputNetworkTests.cpp)
    target_link_libraries(YouKnowOutputNetworkTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowOutputNetworkTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.OutputNetwork COMMAND YouKnowOutputNetworkTests)
    set_tests_properties(YouKnow.OutputNetwork PROPERTIES TIMEOUT 60)

    add_executable(YouKnowPulseBalanceTests Tests/YouKnowPulseBalanceTests.cpp)
    target_link_libraries(YouKnowPulseBalanceTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowPulseBalanceTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.PulseBalance COMMAND YouKnowPulseBalanceTests)
    set_tests_properties(YouKnow.PulseBalance PROPERTIES TIMEOUT 60)

    add_executable(YouKnowCommonVcaOutputTests Tests/YouKnowCommonVcaOutputTests.cpp)
    target_link_libraries(YouKnowCommonVcaOutputTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowCommonVcaOutputTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.CommonVcaOutput COMMAND YouKnowCommonVcaOutputTests)
    set_tests_properties(YouKnow.CommonVcaOutput PROPERTIES TIMEOUT 60)

    add_executable(YouKnowCommonVcaControlNoiseTests Tests/YouKnowCommonVcaControlNoiseTests.cpp)
    target_link_libraries(YouKnowCommonVcaControlNoiseTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.CommonVcaControlNoise COMMAND YouKnowCommonVcaControlNoiseTests)
    set_tests_properties(YouKnow.CommonVcaControlNoise PROPERTIES TIMEOUT 120)

    add_executable(YouKnowVcfCalibrationTests Tests/YouKnowVcfCalibrationTests.cpp)
    target_link_libraries(YouKnowVcfCalibrationTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.VcfCalibration COMMAND YouKnowVcfCalibrationTests)
    set_tests_properties(YouKnow.VcfCalibration PROPERTIES TIMEOUT 60)

    add_executable(YouKnowVoiceBoardCommandReplayTests Tests/YouKnowVoiceBoardCommandReplayTests.cpp)
    target_link_libraries(YouKnowVoiceBoardCommandReplayTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowVoiceBoardCommandReplayTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.VoiceBoardCommandReplay COMMAND YouKnowVoiceBoardCommandReplayTests)

    add_executable(YouKnowFirmwareControlTraceTests Tests/YouKnowFirmwareControlTraceTests.cpp)
    target_link_libraries(YouKnowFirmwareControlTraceTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareControlTraceTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareControlTrace COMMAND YouKnowFirmwareControlTraceTests)

    # Includes the trace implementation for private PC/PSW protocol fixtures;
    # do not also link YouKnowDSP, which would duplicate that implementation.
    add_executable(YouKnowFirmwareAdcTraceTests Tests/YouKnowFirmwareAdcTraceTests.cpp)
    target_compile_features(YouKnowFirmwareAdcTraceTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareAdcTrace COMMAND YouKnowFirmwareAdcTraceTests)
    set_tests_properties(YouKnow.FirmwareAdcTrace PROPERTIES TIMEOUT 60)

    add_executable(YouKnowFirmwareSerialTraceTests Tests/YouKnowFirmwareSerialTraceTests.cpp)
    target_link_libraries(YouKnowFirmwareSerialTraceTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareSerialTraceTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareSerialTrace COMMAND YouKnowFirmwareSerialTraceTests)
    # The same contract against the C++17 embedded build the Rack compiles.
    add_executable(YouKnowEmbeddedFirmwareSerialTraceTests Tests/YouKnowFirmwareSerialTraceTests.cpp)
    target_link_libraries(YouKnowEmbeddedFirmwareSerialTraceTests PRIVATE YouKnowDSPCxx17)
    set_target_properties(YouKnowEmbeddedFirmwareSerialTraceTests PROPERTIES CXX_STANDARD 17)
    add_test(NAME YouKnow.EmbeddedFirmwareSerialTrace COMMAND YouKnowEmbeddedFirmwareSerialTraceTests)
    set_tests_properties(YouKnow.FirmwareSerialTrace PROPERTIES TIMEOUT 60)

    add_executable(YouKnowFirmwareUartTraceTests Tests/YouKnowFirmwareUartTraceTests.cpp)
    target_link_libraries(YouKnowFirmwareUartTraceTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareUartTraceTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareUartTrace COMMAND YouKnowFirmwareUartTraceTests)
    set_tests_properties(YouKnow.FirmwareUartTrace PROPERTIES TIMEOUT 60)

    add_executable(YouKnowFirmwareAssignerTraceTests Tests/YouKnowFirmwareAssignerTraceTests.cpp)
    target_link_libraries(YouKnowFirmwareAssignerTraceTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareAssignerTraceTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareAssignerTrace COMMAND YouKnowFirmwareAssignerTraceTests)
    set_tests_properties(YouKnow.FirmwareAssignerTrace PROPERTIES TIMEOUT 60)

    add_executable(YouKnowFirmwareAssignerAudioTests Tests/YouKnowFirmwareAssignerAudioTests.cpp)
    target_link_libraries(YouKnowFirmwareAssignerAudioTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareAssignerAudioTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareAssignerAudio COMMAND YouKnowFirmwareAssignerAudioTests)
    set_tests_properties(YouKnow.FirmwareAssignerAudio PROPERTIES TIMEOUT 120)

    add_executable(YouKnowFirmwareAssignerIoTests Tests/YouKnowFirmwareAssignerIoTests.cpp)
    target_link_libraries(YouKnowFirmwareAssignerIoTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareAssignerIoTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareAssignerIo COMMAND YouKnowFirmwareAssignerIoTests)

    add_executable(YouKnowFirmwareAssignerSchedulerTests Tests/YouKnowFirmwareAssignerSchedulerTests.cpp)
    target_link_libraries(YouKnowFirmwareAssignerSchedulerTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareAssignerSchedulerTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareAssignerScheduler COMMAND YouKnowFirmwareAssignerSchedulerTests)
    set_tests_properties(YouKnow.FirmwareAssignerScheduler PROPERTIES TIMEOUT 60)

    add_executable(YouKnowFirmwareSerialPinDecoderTests Tests/YouKnowFirmwareSerialPinDecoderTests.cpp)
    target_link_libraries(YouKnowFirmwareSerialPinDecoderTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareSerialPinDecoderTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareSerialPinDecoder COMMAND YouKnowFirmwareSerialPinDecoderTests)
    set_tests_properties(YouKnow.FirmwareSerialPinDecoder PROPERTIES TIMEOUT 60)

    add_executable(YouKnowFirmwareAssignerAudioBridgeTests Tests/YouKnowFirmwareAssignerAudioBridgeTests.cpp)
    target_link_libraries(YouKnowFirmwareAssignerAudioBridgeTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareAssignerAudioBridgeTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareAssignerAudioBridge COMMAND YouKnowFirmwareAssignerAudioBridgeTests)
    set_tests_properties(YouKnow.FirmwareAssignerAudioBridge PROPERTIES TIMEOUT 60)

    add_executable(YouKnowOriginalPerformanceTests Tests/YouKnowOriginalPerformanceTests.cpp)
    target_link_libraries(YouKnowOriginalPerformanceTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowOriginalPerformanceTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.OriginalPerformance COMMAND YouKnowOriginalPerformanceTests)
    add_executable(YouKnowFirmwareLiveAssignerAudioTests Tests/YouKnowFirmwareLiveAssignerAudioTests.cpp)
    target_link_libraries(YouKnowFirmwareLiveAssignerAudioTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareLiveAssignerAudioTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareLiveAssignerAudio COMMAND YouKnowFirmwareLiveAssignerAudioTests)
    set_tests_properties(YouKnow.FirmwareLiveAssignerAudio PROPERTIES TIMEOUT 120)

    add_executable(YouKnowFirmwareSchedulerAudioTests Tests/YouKnowFirmwareSchedulerAudioTests.cpp)
    target_link_libraries(YouKnowFirmwareSchedulerAudioTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareSchedulerAudioTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareSchedulerAudio COMMAND YouKnowFirmwareSchedulerAudioTests)
    set_tests_properties(YouKnow.FirmwareSchedulerAudio PROPERTIES TIMEOUT 120)

    add_executable(YouKnowFirmwareSerialAudioTests Tests/YouKnowFirmwareSerialAudioTests.cpp)
    target_link_libraries(YouKnowFirmwareSerialAudioTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareSerialAudioTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareSerialAudio COMMAND YouKnowFirmwareSerialAudioTests)
    set_tests_properties(YouKnow.FirmwareSerialAudio PROPERTIES TIMEOUT 120)

    add_executable(YouKnowFirmwareLiveParameterAudioTests Tests/YouKnowFirmwareLiveParameterAudioTests.cpp)
    target_link_libraries(YouKnowFirmwareLiveParameterAudioTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowFirmwareLiveParameterAudioTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.FirmwareLiveParameterAudio COMMAND YouKnowFirmwareLiveParameterAudioTests)
    set_tests_properties(YouKnow.FirmwareLiveParameterAudio PROPERTIES TIMEOUT 120)

    add_executable(YouKnowEnvelopeFirmwareTests Tests/YouKnowEnvelopeFirmwareTests.cpp)
    target_link_libraries(YouKnowEnvelopeFirmwareTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowEnvelopeFirmwareTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.EnvelopeFirmware COMMAND YouKnowEnvelopeFirmwareTests)
    # The same contract against the C++17 embedded build the Rack compiles.
    add_executable(YouKnowEmbeddedEnvelopeFirmwareTests Tests/YouKnowEnvelopeFirmwareTests.cpp)
    target_link_libraries(YouKnowEmbeddedEnvelopeFirmwareTests PRIVATE YouKnowDSPCxx17)
    set_target_properties(YouKnowEmbeddedEnvelopeFirmwareTests PROPERTIES CXX_STANDARD 17)
    add_test(NAME YouKnow.EmbeddedEnvelopeFirmware COMMAND YouKnowEmbeddedEnvelopeFirmwareTests)

    add_executable(YouKnowVcaControlTests Tests/YouKnowVcaControlTests.cpp)
    target_link_libraries(YouKnowVcaControlTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.VcaControl COMMAND YouKnowVcaControlTests)

    add_executable(YouKnowEvidenceCalibrationTests Tests/YouKnowEvidenceCalibrationTests.cpp)
    target_link_libraries(YouKnowEvidenceCalibrationTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.EvidenceCalibration COMMAND YouKnowEvidenceCalibrationTests)

    add_executable(YouKnowVcaJunctionTemperatureTests Tests/YouKnowVcaJunctionTemperatureTests.cpp)
    target_link_libraries(YouKnowVcaJunctionTemperatureTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.VcaJunctionTemperature COMMAND YouKnowVcaJunctionTemperatureTests)

    add_executable(YouKnowHardwareRealismProfileTests Tests/YouKnowHardwareRealismProfileTests.cpp)
    target_link_libraries(YouKnowHardwareRealismProfileTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowHardwareRealismProfileTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.HardwareRealismProfile COMMAND YouKnowHardwareRealismProfileTests)
    set_tests_properties(YouKnow.HardwareRealismProfile PROPERTIES TIMEOUT 60)

    add_executable(YouKnowVcaServiceTests Tests/YouKnowVcaServiceTests.cpp)
    target_link_libraries(YouKnowVcaServiceTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.VcaService COMMAND YouKnowVcaServiceTests)

    add_executable(YouKnowHoldRunSnapshotTests Tests/YouKnowHoldRunSnapshotTests.cpp)
    target_link_libraries(YouKnowHoldRunSnapshotTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.HoldRunSnapshot COMMAND YouKnowHoldRunSnapshotTests)

    add_executable(YouKnowChorusClockMuteTests Tests/YouKnowChorusClockMuteTests.cpp)
    target_link_libraries(YouKnowChorusClockMuteTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.ChorusClockMute COMMAND YouKnowChorusClockMuteTests)
    set_tests_properties(YouKnow.VcaControl PROPERTIES TIMEOUT 60)

    add_executable(YouKnowEnvelopeHoldTests Tests/YouKnowEnvelopeHoldTests.cpp)
    target_link_libraries(YouKnowEnvelopeHoldTests PRIVATE YouKnowDSP)
    add_test(NAME YouKnow.EnvelopeHold COMMAND YouKnowEnvelopeHoldTests)
    set_tests_properties(YouKnow.EnvelopeHold PROPERTIES TIMEOUT 90)
    add_executable(YouKnowControlDacBufferTests Tests/YouKnowControlDacBufferTests.cpp)
    target_link_libraries(YouKnowControlDacBufferTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowControlDacBufferTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.ControlDacBuffer COMMAND YouKnowControlDacBufferTests)
    add_executable(YouKnowNoiseCalibrationTests Tests/YouKnowNoiseCalibrationTests.cpp)
    target_link_libraries(YouKnowNoiseCalibrationTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowNoiseCalibrationTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.NoiseCalibration COMMAND YouKnowNoiseCalibrationTests)

    add_executable(YouKnowPwmControlTests Tests/YouKnowPwmControlTests.cpp)
    target_link_libraries(YouKnowPwmControlTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowPwmControlTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.PwmControl COMMAND YouKnowPwmControlTests)

    add_executable(YouKnowDcoRangeTests Tests/YouKnowDcoRangeTests.cpp)
    target_link_libraries(YouKnowDcoRangeTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowDcoRangeTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.DcoRange COMMAND YouKnowDcoRangeTests)

    add_executable(YouKnowDcoClockTests Tests/YouKnowDcoClockTests.cpp)
    target_link_libraries(YouKnowDcoClockTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowDcoClockTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.DcoClock COMMAND YouKnowDcoClockTests)
    set_tests_properties(YouKnow.DcoClock PROPERTIES TIMEOUT 90)

    add_executable(YouKnowDcoCurrentTests Tests/YouKnowDcoCurrentTests.cpp)
    target_link_libraries(YouKnowDcoCurrentTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowDcoCurrentTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.DcoCurrent COMMAND YouKnowDcoCurrentTests)

    add_executable(YouKnowDcoComponentsTests Tests/YouKnowDcoComponentsTests.cpp)
    target_link_libraries(YouKnowDcoComponentsTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowDcoComponentsTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.DcoComponents COMMAND YouKnowDcoComponentsTests)

    add_executable(YouKnowDcoResetTests Tests/YouKnowDcoResetTests.cpp)
    target_link_libraries(YouKnowDcoResetTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowDcoResetTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.DcoReset COMMAND YouKnowDcoResetTests)
    set_tests_properties(YouKnow.DcoReset PROPERTIES TIMEOUT 90)

    add_executable(YouKnowDcoSubStorageTests Tests/YouKnowDcoSubStorageTests.cpp)
    target_link_libraries(YouKnowDcoSubStorageTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowDcoSubStorageTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.DcoSubStorage COMMAND YouKnowDcoSubStorageTests)
    set_tests_properties(YouKnow.DcoSubStorage PROPERTIES TIMEOUT 90)

    add_executable(YouKnowChorusEventChronologyTests Tests/YouKnowChorusEventChronologyTests.cpp)
    target_link_libraries(YouKnowChorusEventChronologyTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowChorusEventChronologyTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.ChorusEventChronology COMMAND YouKnowChorusEventChronologyTests)
    set_tests_properties(YouKnow.ChorusEventChronology PROPERTIES TIMEOUT 90)

    add_executable(YouKnowUnisonPhaseTests Tests/YouKnowUnisonPhaseTests.cpp)
    target_link_libraries(YouKnowUnisonPhaseTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowUnisonPhaseTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.UnisonPhase COMMAND YouKnowUnisonPhaseTests)
    set_tests_properties(YouKnow.UnisonPhase PROPERTIES TIMEOUT 90)

    add_executable(YouKnowDcoTemperatureTests Tests/YouKnowDcoTemperatureTests.cpp)
    target_link_libraries(YouKnowDcoTemperatureTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowDcoTemperatureTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.DcoTemperature COMMAND YouKnowDcoTemperatureTests)
    set_tests_properties(YouKnow.DcoTemperature PROPERTIES TIMEOUT 90)

    add_executable(YouKnowVcaTemperatureTests Tests/YouKnowVcaTemperatureTests.cpp)
    target_link_libraries(YouKnowVcaTemperatureTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowVcaTemperatureTests PRIVATE cxx_std_20)
    add_test(NAME YouKnow.VcaTemperature COMMAND YouKnowVcaTemperatureTests)
    set_tests_properties(YouKnow.VcaTemperature PROPERTIES TIMEOUT 90)

    # The U8 input fuzzer's portable build, a unit test on any compiler: it
    # replays the fixed crashes committed in Tests/Fixtures/fuzz/, then a fixed
    # seed's random inputs.
    add_executable(YouKnowDspFuzzReplay Tests/DspFuzz.cpp)
    target_link_libraries(YouKnowDspFuzzReplay PRIVATE YouKnowDSP)
    target_compile_definitions(YouKnowDspFuzzReplay PRIVATE PROTOCODUS_FUZZ_MAIN)
    target_compile_features(YouKnowDspFuzzReplay PRIVATE cxx_std_20)
    file(GLOB YOUKNOW_FUZZ_REPRODUCERS CONFIGURE_DEPENDS
         "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures/fuzz/*")
    add_test(NAME YouKnow.DspFuzzReplay
             COMMAND YouKnowDspFuzzReplay -seed=1 -runs=200 ${YOUKNOW_FUZZ_REPRODUCERS})
    set_tests_properties(YouKnow.DspFuzzReplay PROPERTIES TIMEOUT 300)
    if(YOUKNOW_BUILD_FUZZER)
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fuzz-corpus")
        add_test(NAME YouKnow.DspFuzz
                 COMMAND YouKnowDspFuzz -seed=1 -max_total_time=120 -max_len=4096 -timeout=60
                         -rss_limit_mb=2048 "${CMAKE_CURRENT_BINARY_DIR}/fuzz-corpus")
        set_tests_properties(YouKnow.DspFuzz PROPERTIES TIMEOUT 600)
    endif()

    add_executable(YouKnowEngineTests Tests/YouKnowEngineTests.cpp)
    target_link_libraries(YouKnowEngineTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowEngineTests PRIVATE cxx_std_20)

    add_executable(YouKnowCircuitTests Tests/YouKnowCircuitTests.cpp)
    target_link_libraries(YouKnowCircuitTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowCircuitTests PRIVATE cxx_std_20)

    add_executable(YouKnowChorusBypassTests Tests/YouKnowChorusBypassTests.cpp)
    target_link_libraries(YouKnowChorusBypassTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowChorusBypassTests PRIVATE cxx_std_20)

    add_executable(YouKnowChorusMuteTests Tests/YouKnowChorusMuteTests.cpp)
    target_link_libraries(YouKnowChorusMuteTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowChorusMuteTests PRIVATE cxx_std_20)

    add_executable(YouKnowVcfIntegratorTests
        Tests/YouKnowVcfIntegratorTests.cpp)
    target_link_libraries(YouKnowVcfIntegratorTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowVcfIntegratorTests PRIVATE cxx_std_20)

    add_executable(YouKnowVcfNoiseTests Tests/YouKnowVcfNoiseTests.cpp)
    target_link_libraries(YouKnowVcfNoiseTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowVcfNoiseTests PRIVATE cxx_std_20)

    add_executable(YouKnowSysExTests Tests/YouKnowSysExTests.cpp)
    target_link_libraries(YouKnowSysExTests PRIVATE YouKnowDSP)
    target_compile_features(YouKnowSysExTests PRIVATE cxx_std_20)

    foreach(target YouKnowEngineTests YouKnowCircuitTests YouKnowChorusBypassTests YouKnowChorusMuteTests
                   YouKnowChorusInputLoadingTests YouKnowOutputJackTests YouKnowOutputTrimTests
                   YouKnowHeadphoneOutputTests YouKnowOutputNetworkTests YouKnowPulseBalanceTests YouKnowCommonVcaOutputTests
                   YouKnowCommonVcaControlNoiseTests
                   YouKnowVcfIntegratorTests YouKnowVcfNoiseTests YouKnowSysExTests)
        if(MSVC)
            target_compile_options(${target} PRIVATE /W4 /permissive-)
        else()
            target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
        endif()
    endforeach()

    add_test(NAME YouKnow.Engine COMMAND YouKnowEngineTests)
    add_test(NAME YouKnow.Circuit COMMAND YouKnowCircuitTests)
    add_test(NAME YouKnow.ChorusBypass COMMAND YouKnowChorusBypassTests)
    set_tests_properties(YouKnow.ChorusBypass PROPERTIES TIMEOUT 60)
    add_test(NAME YouKnow.ChorusMute COMMAND YouKnowChorusMuteTests)
    set_tests_properties(YouKnow.ChorusMute PROPERTIES TIMEOUT 60)
    add_test(NAME YouKnow.VcfIntegrator COMMAND YouKnowVcfIntegratorTests)
    add_test(NAME YouKnow.VcfNoise COMMAND YouKnowVcfNoiseTests)
    add_test(NAME YouKnow.SysEx COMMAND YouKnowSysExTests)

    if(YOUKNOW_BUILD_TOOLS)
        add_test(NAME YouKnow.ChorusNoise COMMAND YouKnowChorusNoiseAudit --self-test)
        set_tests_properties(YouKnow.ChorusNoise PROPERTIES TIMEOUT 60)
        add_test(NAME YouKnow.DcoFirmwareTiming
                 COMMAND YouKnowDcoFirmwareTimingAudit --self-test)
        add_test(NAME YouKnow.CalibrationEvents
                 COMMAND YouKnowRenderCalibrationEvents --self-test)
        add_test(NAME YouKnow.CalibrationTakes
                 COMMAND YouKnowMakeCalibrationTakes --self-test)
        set_tests_properties(YouKnow.CalibrationTakes PROPERTIES TIMEOUT 60)
        # Guards the renderer of the local technique takes: it renders a short
        # take to a temporary directory and checks that the audio is finite,
        # audible and written as a readable WAV.
        add_test(NAME YouKnow.RenderDemos
                 COMMAND YouKnowRenderDemos --smoke
                         "${CMAKE_CURRENT_BINARY_DIR}/demo-smoke")
        set_tests_properties(YouKnow.RenderDemos PROPERTIES TIMEOUT 60)

        # Guards the renderer of the local composition. It
        # checks the whole score against each preset's polyphony and key mode,
        # then renders one part at the shipping quality rung and checks that
        # the audio is finite, audible and written as a readable 24-bit WAV.
        add_test(NAME YouKnow.RenderComposition
                 COMMAND YouKnowRenderComposition --smoke
                         "${CMAKE_CURRENT_BINARY_DIR}/composition-smoke")
        set_tests_properties(YouKnow.RenderComposition PROPERTIES TIMEOUT 120)

        add_test(NAME YouKnow.ShowcaseScores COMMAND YouKnowRenderShowcase --check)
        set_tests_properties(YouKnow.ShowcaseScores PROPERTIES TIMEOUT 30)

        # Each renders its demos twice at the deepest quality rung.
        add_test(NAME YouKnow.AudioDemos
                 COMMAND RenderYouKnowPresetDemos --check
                         "${CMAKE_CURRENT_SOURCE_DIR}/Docs/audio/midi")
        set_tests_properties(YouKnow.AudioDemos PROPERTIES TIMEOUT 3600)
        add_test(NAME YouKnow.MoreDemos
                 COMMAND RenderYouKnowPresetDemos --more --check
                         "${CMAKE_CURRENT_SOURCE_DIR}/Docs/audio/midi/more")
        set_tests_properties(YouKnow.MoreDemos PROPERTIES TIMEOUT 3600)

        add_test(NAME YouKnow.RenderOriginalPresets
                 COMMAND YouKnowRenderOriginalPresets --smoke
                         "${CMAKE_CURRENT_BINARY_DIR}/original-presets-smoke")
        set_tests_properties(YouKnow.RenderOriginalPresets PROPERTIES TIMEOUT 120)

        if(Python3_Interpreter_FOUND)
            add_test(NAME YouKnow.OriginalPresetDemoTools
                     COMMAND "${Python3_EXECUTABLE}"
                             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/OriginalPresetDemoToolsTests.py")
            set_tests_properties(YouKnow.OriginalPresetDemoTools PROPERTIES TIMEOUT 120)
        endif()

        # Fast integration coverage for the long-form factory gain auditor. It
        # uses the same mappings, meters, ownership guard and fixed preview
        # path as a full run, with a two-preset shortened score.
        add_test(NAME YouKnow.AuditFactoryPresets
                 COMMAND YouKnowAuditFactoryPresets --smoke
                         "${CMAKE_CURRENT_BINARY_DIR}/factory-audit-smoke")
        # The accepted coupled profile keeps all cards advancing; this smoke
        # also covers sixteen original-program scores and took 131 s during
        # the promotion checks. Allow shared-runner margin without a new oracle.
        set_tests_properties(YouKnow.AuditFactoryPresets PROPERTIES TIMEOUT 240)

        # Factory trims belong to the shipping physical profile. Enforce the
        # product level band on full-length scores in BOTH playback modes.
        add_test(NAME YouKnow.PresetLevels
                 COMMAND YouKnowCalibratePresets --check --smoke
                         "${CMAKE_CURRENT_BINARY_DIR}/preset-level-smoke.csv")
        # Selected circuit refinements measured about 2.4x whole-engine CPU.
        # Windows completed 12/30 full-score rows in the former 480-second
        # budget. Retain the scores, meters and gates, with shared-runner margin.
        set_tests_properties(YouKnow.PresetLevels PROPERTIES TIMEOUT 1800 COST 100)

        # Wall-clock/CPU measurements are informational and intentionally not
        # gated. CI checks deterministic work algebra and raw-float parity
        # between the shipping and counter-instrumented builds instead.
        add_test(NAME YouKnow.OversamplingAuditContract
                 COMMAND ${CMAKE_COMMAND}
                         "-DNORMAL_AUDIT=$<TARGET_FILE:YouKnowOversamplingAudit>"
                         "-DWORK_AUDIT=$<TARGET_FILE:YouKnowOversamplingWorkAudit>"
                         -P "${CMAKE_CURRENT_SOURCE_DIR}/Tools/CheckOversamplingAudit.cmake")
        set_tests_properties(YouKnow.OversamplingAuditContract
                             PROPERTIES TIMEOUT 300)

        add_test(NAME YouKnow.ChorusDenseWork
                 COMMAND YouKnowOversamplingWorkAudit --dense-input-self-test)
        set_tests_properties(YouKnow.ChorusDenseWork PROPERTIES TIMEOUT 120)

        add_test(NAME YouKnow.DcoScanQualityContract
                 COMMAND YouKnowDcoScanQualityAudit --self-test)
        add_test(NAME YouKnow.VcfBbdQualityContract
                 COMMAND YouKnowVcfBbdQualityAudit --self-test)
        # The full continuous-time oracle relies on target-native long-double
        # arithmetic. On x64 the bounded shipping test is the portability gate:
        # it keeps every production boundary and selector ledger, without the
        # architecture-sensitive reference solve that is not used for x64
        # admission.
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|x64)$"
           OR CMAKE_GENERATOR_PLATFORM STREQUAL "x64")
            set(YOUKNOW_BBD_DYNAMIC_TEST_ARGUMENT --shipping-self-test)
            set(YOUKNOW_BBD_DYNAMIC_TEST_TIMEOUT 60)
            set(YOUKNOW_BBD_DYNAMIC_TEST_COST 10)
        else()
            set(YOUKNOW_BBD_DYNAMIC_TEST_ARGUMENT --self-test)
            set(YOUKNOW_BBD_DYNAMIC_TEST_TIMEOUT 900)
            set(YOUKNOW_BBD_DYNAMIC_TEST_COST 70)
        endif()
        add_test(NAME YouKnow.BbdDynamicQualityContract
                 COMMAND YouKnowBbdDynamicQualityAudit
                         ${YOUKNOW_BBD_DYNAMIC_TEST_ARGUMENT})
        add_test(NAME YouKnow.VcfDynamicQualityContract
                 COMMAND YouKnowVcfDynamicQualityAudit --self-test)
        add_test(NAME YouKnow.PassiveHoldTimingContract
                 COMMAND YouKnowPassiveHoldTimingAudit --self-test)
        add_test(NAME YouKnow.HighPassNetworkContract
                 COMMAND YouKnowHighPassNetworkAudit --self-test)
        add_test(NAME YouKnow.NoiseSourceQualityContract
                 COMMAND YouKnowNoiseSourceQualityAudit --self-test)
        set_tests_properties(YouKnow.DcoScanQualityContract
                             YouKnow.VcfBbdQualityContract
                             YouKnow.VcfDynamicQualityContract
                             YouKnow.PassiveHoldTimingContract
                             YouKnow.HighPassNetworkContract
                             YouKnow.NoiseSourceQualityContract
                             PROPERTIES TIMEOUT 300)
        set_tests_properties(YouKnow.BbdDynamicQualityContract
                             PROPERTIES TIMEOUT
                                        ${YOUKNOW_BBD_DYNAMIC_TEST_TIMEOUT}
                                        COST
                                        ${YOUKNOW_BBD_DYNAMIC_TEST_COST})
    endif()
    # The engine suite renders the complete factory-balance corpus, while the
    # circuit suite re-solves reference ODE models at high internal rates.
    # Address/undefined sanitizers make both substantially slower; retain
    # runaway guards with enough margin for universal macOS builds and loaded
    # CI workers instead of intermittently timing out valid coverage.
    # The sanitizer can arrive through a configuration's own flags, the linker
    # flags or an explicit option as well as CMAKE_CXX_FLAGS, so every
    # configuration this tree can build is examined. A multi-config generator
    # picks its configuration at build time and ignores CMAKE_BUILD_TYPE
    # entirely, so reading only the flags that variable names would miss a
    # sanitized Debug under Xcode, Visual Studio or Ninja Multi-Config.
    option(YOUKNOW_SANITIZER_BUILD
        "Widen test timeouts and tell the suites the build is instrumented" OFF)
    get_property(YOUKNOW_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    if(YOUKNOW_MULTI_CONFIG)
        set(YOUKNOW_CANDIDATE_CONFIGS ${CMAKE_CONFIGURATION_TYPES})
    else()
        set(YOUKNOW_CANDIDATE_CONFIGS "${CMAKE_BUILD_TYPE}")
    endif()
    set(YOUKNOW_SANITIZED_CONFIGS "")
    foreach(config IN LISTS YOUKNOW_CANDIDATE_CONFIGS)
        string(TOUPPER "${config}" YOUKNOW_CONFIG_UPPER)
        if("${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${YOUKNOW_CONFIG_UPPER}} ${CMAKE_EXE_LINKER_FLAGS} ${CMAKE_EXE_LINKER_FLAGS_${YOUKNOW_CONFIG_UPPER}}"
           MATCHES "fsanitize")
            list(APPEND YOUKNOW_SANITIZED_CONFIGS "${config}")
        endif()
    endforeach()
    if(YOUKNOW_SANITIZER_BUILD OR YOUKNOW_SANITIZED_CONFIGS)
        # A timeout is per-test, not per-configuration, and CTest runs one
        # configuration at a time: widen whenever any of them is instrumented,
        # because a longer bound never turns a healthy run red. Every test's
        # bound is scaled once registration is complete, at the end of this file.
        # The suites also have to know, because one of them asserts the engine
        # renders faster than realtime and instrumentation makes that false.
        # Compiler macros do not cover the cases this branch does -- GCC with
        # only -fsanitize=undefined defines nothing a test can see -- so the
        # build system tells them directly and the two decisions cannot drift
        # apart. The definition is per-configuration, so a Release build in a
        # tree that also carries a sanitized Debug keeps that assertion.
        if(YOUKNOW_SANITIZER_BUILD)
            set(YOUKNOW_SANITIZER_DEFINITION YOUKNOW_SANITIZER_BUILD=1)
        else()
            set(YOUKNOW_SANITIZER_DEFINITION
                "$<$<IN_LIST:$<CONFIG>,${YOUKNOW_SANITIZED_CONFIGS}>:YOUKNOW_SANITIZER_BUILD=1>")
        endif()
        foreach(target YouKnowEngineTests YouKnowCircuitTests YouKnowChorusBypassTests YouKnowSysExTests)
            target_compile_definitions(${target} PRIVATE
                "${YOUKNOW_SANITIZER_DEFINITION}")
        endforeach()
    endif()
    # U7: the timed runs, Release only and never instrumented. CpuBudget times
    # the preset demos on one thread against the budget in
    # Tools/RenderPresetDemos.cpp; EnginePerformance runs the engine suite's
    # two wall-clock fences (YOUKNOW_PERFORMANCE_TESTS_ONLY).
    if(CMAKE_BUILD_TYPE STREQUAL "Release"
       AND NOT (YOUKNOW_SANITIZER_BUILD OR YOUKNOW_SANITIZED_CONFIGS))
        add_test(NAME YouKnow.EnginePerformance COMMAND YouKnowEngineTests)
        set_tests_properties(YouKnow.EnginePerformance PROPERTIES
            ENVIRONMENT YOUKNOW_PERFORMANCE_TESTS_ONLY=1 RUN_SERIAL TRUE TIMEOUT 300)
        if(YOUKNOW_BUILD_TOOLS)
            add_test(NAME YouKnow.CpuBudget
                     COMMAND RenderYouKnowPresetDemos --cpu --json "${CMAKE_BINARY_DIR}/cpu.json"
                             "${CMAKE_CURRENT_SOURCE_DIR}/Docs/audio/midi")
            set_tests_properties(YouKnow.CpuBudget PROPERTIES RUN_SERIAL TRUE TIMEOUT 7200)
        endif()
    endif()
    # The warm-up fixture advances up to 900 s of internal samples for
    # four configurations. With the accepted circuit reconstruction the
    # complete suite takes 805 s on Linux CI (631 s Windows, 405 s macOS),
    # leaving too little runner-speed margin under the former 900 s bound.
    # Keep every assertion and warm-up interval; this is a bounded hang
    # guard, separate from the suite's explicit performance assertions.
    set(YOUKNOW_ENGINE_TEST_TIMEOUT 1800)
    set(YOUKNOW_CIRCUIT_TEST_TIMEOUT 90)
    set_tests_properties(YouKnow.Engine PROPERTIES
        TIMEOUT ${YOUKNOW_ENGINE_TEST_TIMEOUT}
        COST 90)
    set_tests_properties(YouKnow.Circuit PROPERTIES
        TIMEOUT ${YOUKNOW_CIRCUIT_TEST_TIMEOUT})
    # The integrator bound was 60 s. The solver-ladder fixtures added in the
    # 2026-08-23 pass run the independent 96-substep reference solve at two
    # internal grids for three rungs, settle three self-oscillating limit
    # cycles, and repeat the zero-input cap sweep for four more kernel
    # combinations, which takes the suite to about 11 s run alone on the
    # reference x86-64 part. Raised so the guard catches a hang rather than a
    # slow or shared runner.
    set_tests_properties(YouKnow.VcfIntegrator PROPERTIES TIMEOUT 180)

    if(YOUKNOW_BUILD_PLUGIN)
        add_executable(YouKnowOriginalPerformancePluginTests Tests/YouKnowOriginalPerformancePluginTests.cpp)
        target_link_libraries(YouKnowOriginalPerformancePluginTests PRIVATE YouKnow)
        target_include_directories(YouKnowOriginalPerformancePluginTests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/Source"
            "$<TARGET_PROPERTY:YouKnow,JUCE_GENERATED_SOURCES_DIRECTORY>"
            "$<TARGET_PROPERTY:YouKnow,INCLUDE_DIRECTORIES>")
        target_compile_features(YouKnowOriginalPerformancePluginTests PRIVATE cxx_std_20)
        add_test(NAME YouKnow.OriginalPerformancePlugin COMMAND YouKnowOriginalPerformancePluginTests)
        add_executable(YouKnowPluginProcessorTests Tests/PluginProcessorTests.cpp)
        target_link_libraries(YouKnowPluginProcessorTests PRIVATE YouKnow)
        target_include_directories(YouKnowPluginProcessorTests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/Source"
            "$<TARGET_PROPERTY:YouKnow,JUCE_GENERATED_SOURCES_DIRECTORY>"
            "$<TARGET_PROPERTY:YouKnow,INCLUDE_DIRECTORIES>")
        target_compile_features(YouKnowPluginProcessorTests PRIVATE cxx_std_20)

        if(MSVC)
            target_compile_options(YouKnowPluginProcessorTests PRIVATE /W4 /permissive-)
        else()
            target_compile_options(YouKnowPluginProcessorTests PRIVATE
                -Wall -Wextra -Wpedantic)
        endif()

        add_test(NAME YouKnow.PluginProcessor COMMAND YouKnowPluginProcessorTests)
        # The accepted circuit reconstruction advances all six physical cards
        # at the local processing rates. The former Windows suite took 84 s;
        # the measured 2.25-2.44x processing cost now exceeds its 180 s bound
        # (macOS completes in 114 s). Keep every assertion and render unchanged,
        # with a bounded hang guard that permits slower shared CI machines.
        set_tests_properties(YouKnow.PluginProcessor PROPERTIES TIMEOUT 480)
        # The render tier writes the README screenshot (G2) into the build
        # directory; the main build publishes it as Docs/screenshots/youknow.png.
        add_test(NAME YouKnow.EditorRender COMMAND YouKnowPluginProcessorTests)
        set_tests_properties(YouKnow.EditorRender PROPERTIES TIMEOUT 120
            ENVIRONMENT "YOUKNOW_EDITOR_RENDER_TEST_ONLY=1;YOUKNOW_EDITOR_SNAPSHOT=${CMAKE_BINARY_DIR}/render/youknow.png")

        # Exercise the shipping processor and editor with reproducible control
        # storms. Timing is reported separately from correctness: shared CI
        # machines cannot provide a meaningful audio-deadline guarantee.
        find_package(Threads REQUIRED)
        add_executable(YouKnowControlFuzz Tools/FuzzControls.cpp)
        target_link_libraries(YouKnowControlFuzz PRIVATE YouKnow Threads::Threads)
        if(APPLE)
            target_link_libraries(YouKnowControlFuzz PRIVATE "-framework CoreFoundation")
        endif()
        target_include_directories(YouKnowControlFuzz PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/Source"
            "$<TARGET_PROPERTY:YouKnow,JUCE_GENERATED_SOURCES_DIRECTORY>"
            "$<TARGET_PROPERTY:YouKnow,INCLUDE_DIRECTORIES>")
        target_compile_features(YouKnowControlFuzz PRIVATE cxx_std_20)
        add_test(NAME YouKnow.ControlFuzz COMMAND YouKnowControlFuzz --quick)
        set_tests_properties(YouKnow.ControlFuzz PROPERTIES TIMEOUT 90)

        # The U4 parameter-extremes matrix (Tests/ParameterMatrix.h). The
        # test runs one rotated shard of 256; main-build.yml runs them all.
        add_executable(YouKnowParameterMatrixTests Tests/ParameterMatrixTests.cpp)
        target_link_libraries(YouKnowParameterMatrixTests PRIVATE YouKnow)
        target_include_directories(YouKnowParameterMatrixTests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/Source"
            "$<TARGET_PROPERTY:YouKnow,JUCE_GENERATED_SOURCES_DIRECTORY>"
            "$<TARGET_PROPERTY:YouKnow,INCLUDE_DIRECTORIES>")
        target_compile_features(YouKnowParameterMatrixTests PRIVATE cxx_std_20)
        add_test(NAME YouKnow.ParameterMatrix
            COMMAND YouKnowParameterMatrixTests --jobs 4 --rotation --shard 0/256)
        set_tests_properties(YouKnow.ParameterMatrix PROPERTIES TIMEOUT 600)

        # U11: every parameter, the host's and the editor's, reaches held and
        # new notes after long play (the shared matrix's --reach; its tier is
        # unit, from the default rule below). The whole test, 72 changes of a
        # 13 s phrase, takes 9 min on 4 threads of an M-series Mac
        # (2026-11-15), and the ASan + UBSan build runs this processor 35 to
        # 65 times slower (PluginProcessor and ParameterMatrix in ci.yml run
        # 43650304346 against macOS CI and that Mac): many hours, past the
        # sanitizers job's whole budget. As the matrix runs one shard there,
        # that build runs the parameters whose index modulo 24 is 0 (Volume,
        # VCA Level, VCF Solver; 79 s on the Mac), the same processor paths
        # under the sanitizers; every other build runs them all.
        if(YOUKNOW_SANITIZER_BUILD OR YOUKNOW_SANITIZED_CONFIGS)
            add_test(NAME YouKnow.ParameterReach
                COMMAND YouKnowParameterMatrixTests --reach --jobs 4 --reach-shard 0/24)
        else()
            add_test(NAME YouKnow.ParameterReach
                COMMAND YouKnowParameterMatrixTests --reach --jobs 4)
        endif()
        set_tests_properties(YouKnow.ParameterReach PROPERTIES TIMEOUT 3600 COST 80)

        if(YOUKNOW_BUILD_CLAP)
            find_package(Threads REQUIRED)
            add_executable(YouKnowCLAPBundleSmokeTests
                Tests/CLAPBundleSmokeTests.cpp)
            target_link_libraries(YouKnowCLAPBundleSmokeTests PRIVATE
                clap-core Threads::Threads ${CMAKE_DL_LIBS})
            target_compile_features(YouKnowCLAPBundleSmokeTests PRIVATE cxx_std_20)
            add_dependencies(YouKnowCLAPBundleSmokeTests YouKnow_CLAP)
            add_test(NAME YouKnow.CLAPBundle
                COMMAND YouKnowCLAPBundleSmokeTests
                        "$<TARGET_FILE:YouKnow_CLAP>" "${PROJECT_VERSION}")
            set_tests_properties(YouKnow.CLAPBundle PROPERTIES TIMEOUT 60)
        endif()

        # Exercise the product through the same dynamically loaded VST3
        # boundary a DAW uses. This complements the processor tests; it is
        # deliberately small and does not pretend to replace host/vendor
        # validation of the final signed package.
        add_executable(YouKnowVST3BundleSmokeTests
            Tests/VST3BundleSmokeTests.cpp)
        target_link_libraries(YouKnowVST3BundleSmokeTests PRIVATE
            juce::juce_audio_processors_headless
            juce::juce_recommended_config_flags)
        target_compile_definitions(YouKnowVST3BundleSmokeTests PRIVATE
            JUCE_PLUGINHOST_VST3=1
            JUCE_USE_CURL=0
            JUCE_WEB_BROWSER=0)
        target_compile_features(YouKnowVST3BundleSmokeTests PRIVATE
            cxx_std_20)
        if(MSVC)
            target_compile_options(YouKnowVST3BundleSmokeTests PRIVATE /W4 /permissive-)
        else()
            target_compile_options(YouKnowVST3BundleSmokeTests PRIVATE
                -Wall -Wextra -Wpedantic)
        endif()
        add_dependencies(YouKnowVST3BundleSmokeTests YouKnow_VST3)

        if(APPLE)
            set(youknow_vst3_test_bundle "$<TARGET_BUNDLE_DIR:YouKnow_VST3>")
        else()
            # JUCE puts the binary in Contents/<architecture>-<platform>.
            set(youknow_vst3_test_bundle "$<TARGET_FILE_DIR:YouKnow_VST3>/../..")
        endif()
        add_test(NAME YouKnow.VST3Bundle
            COMMAND YouKnowVST3BundleSmokeTests
                    "${youknow_vst3_test_bundle}" "${PROJECT_VERSION}")
        set_tests_properties(YouKnow.VST3Bundle PROPERTIES TIMEOUT 60)

        if(APPLE)
            # Register only the just-built AU factory within the test process;
            # never install a component or discover an unrelated installed AU.
            add_executable(YouKnowAUBundleSmokeTests Tests/AUBundleSmokeTests.cpp)
            target_link_libraries(YouKnowAUBundleSmokeTests PRIVATE
                "-framework AudioToolbox" "-framework AudioUnit" "-framework CoreFoundation")
            target_compile_features(YouKnowAUBundleSmokeTests PRIVATE cxx_std_20)
            target_compile_options(YouKnowAUBundleSmokeTests PRIVATE
                -Wall -Wextra -Wpedantic)
            add_dependencies(YouKnowAUBundleSmokeTests YouKnow_AU)
            add_test(NAME YouKnow.AUBundle
                COMMAND YouKnowAUBundleSmokeTests
                        "$<TARGET_BUNDLE_DIR:YouKnow_AU>" "${PROJECT_VERSION}")
            set_tests_properties(YouKnow.AUBundle PROPERTIES TIMEOUT 60)
        endif()
    endif()
endif()

# Test tiers: every registered test carries exactly one label so CI selects
# tiers with `ctest -L <tier>`. Control and DSP input fuzzing and the
# parameter matrix are the fuzz tier, the preset demos the audio tier, the
# editor screenshot the render tier, the timed runs the perf tier; everything
# else is a unit contract.
get_property(youknow_tests DIRECTORY PROPERTY TESTS)
foreach(test IN LISTS youknow_tests)
    if(test MATCHES "^YouKnow[.](ControlFuzz|DspFuzz|ParameterMatrix)$")
        set_tests_properties(${test} PROPERTIES LABELS fuzz)
    elseif(test MATCHES "^YouKnow[.](AudioDemos|MoreDemos)$")
        set_tests_properties(${test} PROPERTIES LABELS audio)
    elseif(test MATCHES "^YouKnow[.](CpuBudget|EnginePerformance)$")
        set_tests_properties(${test} PROPERTIES LABELS perf)
    elseif(test STREQUAL "YouKnow.EditorRender")
        set_tests_properties(${test} PROPERTIES LABELS render)
    else()
        set_tests_properties(${test} PROPERTIES LABELS unit)
    endif()
    # Timeouts are hang guards sized for uninstrumented builds. ASan + UBSan
    # run the engine about ten times slower, but the JUCE processor and editor
    # about twenty-five: on the Linux CI image YouKnow.PluginProcessor took
    # 152 s plain and 3675 s instrumented, and ControlFuzz 850 s of its former
    # 900 s bound (CI run 161, 2026-10-27). Runner speed varies by about 1.4x,
    # so ten times the plain bound timed both out on healthy runs (162, 163).
    if(YOUKNOW_SANITIZER_BUILD OR YOUKNOW_SANITIZED_CONFIGS)
        get_test_property(${test} TIMEOUT timeout)
        if(timeout)
            if(test MATCHES "^YouKnow[.](PluginProcessor|ControlFuzz)$")
                math(EXPR timeout "${timeout} * 25")
            else()
                math(EXPR timeout "${timeout} * 10")
            endif()
            set_tests_properties(${test} PROPERTIES TIMEOUT ${timeout})
        endif()
    endif()
endforeach()
