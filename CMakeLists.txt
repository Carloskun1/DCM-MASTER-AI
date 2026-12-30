cmake_minimum_required(VERSION 3.22)

project(DcmMasterAi VERSION 1.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

if(NOT MSVC)
    set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG")
else()
    # Static MSVC runtime: the VST3 and standalone EXE load without the
    # Microsoft Visual C++ Redistributable (fixes FL Studio scan failures).
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# JUCE platform capability flags (Linux container: no Xrandr/Xinerama/Xcursor
# dev headers; JUCE dlopens those libraries, features disabled safely).
add_compile_definitions(
    JUCE_USE_XRANDR=0
    JUCE_USE_XINERAMA=0
    JUCE_USE_XCURSOR=0
    JUCE_USE_XRENDER=0
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_USE_CAMERA=0
    JUCE_MODAL_LOOPS_PERMITTED=0
    JUCE_REPORT_APP_USAGE=0
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_USE_LAME_AUDIO_FORMAT=1
)

add_subdirectory(ThirdParty/JUCE)

juce_add_plugin(DcmMasterAi
    COMPANY_NAME "DCM Records"
    COMPANY_WEBSITE "https://github.com/Carloskun1/DCM-MASTER-AI"
    COMPANY_EMAIL "Carloskun1@users.noreply.github.com"
    PLUGIN_MANUFACTURER_CODE Dcrm
    PLUGIN_CODE Dmai
    FORMATS VST3 AU Standalone
    PRODUCT_NAME "DCM MASTER AI"
    DESCRIPTION "DCM MASTER AI - professional AI audio mixing and mastering"
    BUNDLE_ID "com.dcmrecords.dcmmasterai"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Dynamics
)

target_sources(DcmMasterAi PRIVATE
    Source/DcmProcessor.cpp
    Source/DcmEditor.cpp
    Source/Dsp/DcmEngine.cpp
    Source/Dsp/DcmMeters.cpp
    Source/AI/DcmFeatures.cpp
    Source/AI/DcmGenreModel.cpp
    Source/AI/DcmPlanner.cpp
    Source/AI/DcmAnalyzer.cpp
    Source/Offline/DcmAudioFile.cpp
    Source/Offline/DcmOfflineMaster.cpp
    Source/Standalone/DcmStandaloneSession.cpp
)

target_compile_definitions(DcmMasterAi PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    DCM_VERSION="1.2.0"
    DCM_COMPANY="DCM Records"
    DCM_PRODUCT="DCM MASTER AI"
)

target_link_libraries(DcmMasterAi
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
    PUBLIC
        juce::juce_recommended_config_flags
)

# Headless DSP/AI self-test (no GUI, no plugin wrapper).
add_executable(dcm_selftest
    Tests/DspSelfTest.cpp
    Source/Dsp/DcmEngine.cpp
    Source/Dsp/DcmMeters.cpp
    Source/AI/DcmFeatures.cpp
    Source/AI/DcmGenreModel.cpp
    Source/AI/DcmPlanner.cpp
    Source/AI/DcmAnalyzer.cpp
    Source/Offline/DcmAudioFile.cpp
    Source/Offline/DcmOfflineMaster.cpp
    Source/Standalone/DcmStandaloneSession.cpp
)
target_compile_definitions(dcm_selftest PRIVATE DCM_SELFTEST=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(dcm_selftest PRIVATE juce::juce_dsp juce::juce_audio_formats juce::juce_audio_basics juce::juce_recommended_config_flags)

if(MSVC)
    target_compile_options(DcmMasterAi PRIVATE /utf-8)
    target_compile_options(dcm_selftest PRIVATE /utf-8)
endif()

# The VST3 SDK's moduleinfo writer emits trailing commas (its own parser accepts
# them); normalize the generated bundle metadata to strict JSON after build.
if(TARGET DcmMasterAi_VST3)
    get_target_property(DCM_VST3_ARTEFACT DcmMasterAi_VST3 JUCE_PLUGIN_ARTEFACT_FILE)
    if(DCM_VST3_ARTEFACT)
        add_custom_command(TARGET DcmMasterAi_VST3 POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                "-DMODULEINFO_FILE=${DCM_VST3_ARTEFACT}/Contents/Resources/moduleinfo.json"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/NormalizeModuleInfo.cmake"
            VERBATIM)
    endif()
endif()
