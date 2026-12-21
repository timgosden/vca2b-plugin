cmake_minimum_required(VERSION 3.24)
project(VCA2B VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

# JUCE: local checkout if given, otherwise download.
if(DEFINED JUCE_DIR AND EXISTS "${JUCE_DIR}/CMakeLists.txt")
    add_subdirectory("${JUCE_DIR}" juce)
else()
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.4
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

# Neural Amp Modeler core (MIT), pinned. Only its sources are used, not its own CMake project.
if(DEFINED NAM_DIR AND EXISTS "${NAM_DIR}/NAM/dsp.h")
    set(nam_SOURCE_DIR "${NAM_DIR}")
else()
    FetchContent_Declare(nam
        GIT_REPOSITORY https://github.com/sdatkinson/NeuralAmpModelerCore.git
        GIT_TAG 98e6836298529c130241c3a54fc990a2c841f3ec
        GIT_SUBMODULES Dependencies/eigen
        SOURCE_SUBDIR do-not-add)
    FetchContent_MakeAvailable(nam)
endif()

file(GLOB NAM_SOURCES "${nam_SOURCE_DIR}/NAM/*.cpp" "${nam_SOURCE_DIR}/NAM/wavenet/*.cpp" "${nam_SOURCE_DIR}/NAM/standard/a2/*.cpp")
add_library(nam_headers INTERFACE)
target_include_directories(nam_headers SYSTEM INTERFACE
    "${nam_SOURCE_DIR}"
    "${nam_SOURCE_DIR}/NAM"
    "${nam_SOURCE_DIR}/Dependencies"
    "${nam_SOURCE_DIR}/Dependencies/nlohmann"
    "${nam_SOURCE_DIR}/Dependencies/eigen")
target_compile_definitions(nam_headers INTERFACE NAM_SAMPLE_FLOAT NOMINMAX)

# NAM registers its model architectures from static initialisers, so the whole archive must be
# linked or the linker drops them ("No config parser registered for architecture").
add_library(nam_core STATIC ${NAM_SOURCES})
target_link_libraries(nam_core PUBLIC nam_headers)
set_target_properties(nam_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
set(NAM_LINK "$<LINK_LIBRARY:WHOLE_ARCHIVE,nam_core>")
if(NOT MSVC)
    target_compile_options(nam_core PRIVATE -O3 -w)
endif()

# The compressor model itself: plain C++, shared by the plugin and the offline tools.
add_library(vca2b_model STATIC Source/Vca2bModel.cpp Source/TubeStages.cpp)
target_include_directories(vca2b_model PUBLIC Source)
target_link_libraries(vca2b_model PUBLIC nam_headers)
set_target_properties(vca2b_model PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT DEFINED VCA2B_FORMATS)
    if(APPLE)
        set(VCA2B_FORMATS AU VST3)
    else()
        set(VCA2B_FORMATS VST3)
    endif()
endif()

juce_add_plugin(VCA2B
    COMPANY_NAME "Norcoast Audio"
    BUNDLE_ID "com.norcoast.vca2b"
    PLUGIN_MANUFACTURER_CODE NCAU
    PLUGIN_CODE Vc2B
    FORMATS ${VCA2B_FORMATS}
    PRODUCT_NAME "Tube-Tone VCA-2B"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    AU_MAIN_TYPE kAudioUnitType_Effect
    VST3_CATEGORIES Fx Dynamics)

set(VCA2B_PLUGIN_SOURCES
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/NamStage.cpp)
target_sources(VCA2B PRIVATE ${VCA2B_PLUGIN_SOURCES})

target_compile_definitions(VCA2B PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(VCA2B
    PRIVATE
        vca2b_model
        ${NAM_LINK}
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

# Developer tools: panel screenshot (Linux, under xvfb) and the offline render used for fitting.
option(VCA2B_BUILD_TOOLS "Build the screenshot and render tools" OFF)
if(VCA2B_BUILD_TOOLS)
    juce_add_console_app(VCA2BShot PRODUCT_NAME "VCA2BShot")
    target_sources(VCA2BShot PRIVATE Tools/Shot.cpp ${VCA2B_PLUGIN_SOURCES})
    target_compile_definitions(VCA2BShot PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Build_Standalone=0)
    target_link_libraries(VCA2BShot PRIVATE vca2b_model ${NAM_LINK} juce::juce_audio_utils juce::juce_dsp juce::juce_recommended_config_flags)

    juce_add_console_app(VCA2BTest PRODUCT_NAME "VCA2BTest")
    target_sources(VCA2BTest PRIVATE Tools/ProcessorTest.cpp ${VCA2B_PLUGIN_SOURCES})
    target_compile_definitions(VCA2BTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(VCA2BTest PRIVATE vca2b_model ${NAM_LINK} juce::juce_audio_utils juce::juce_dsp juce::juce_recommended_config_flags)

    # Plugin Doctor style bench (Tools/bench.py drives it)
    juce_add_console_app(BenchRun PRODUCT_NAME "BenchRun")
    target_sources(BenchRun PRIVATE Tools/BenchRun.cpp ${VCA2B_PLUGIN_SOURCES})
    target_compile_definitions(BenchRun PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Build_Standalone=0)
    target_link_libraries(BenchRun PRIVATE vca2b_model ${NAM_LINK} juce::juce_audio_utils juce::juce_dsp juce::juce_recommended_config_flags)

    add_executable(vca2b-render Tools/Render.cpp)
    target_link_libraries(vca2b-render PRIVATE vca2b_model)
endif()

# Guided re-amp capture app for measuring the hardware.
juce_add_binary_data(VCA2BCaptureData SOURCES
    Capture/VCA2B-capture-signal.flac
    Capture/VCA2B-capture-signal.json
    Capture/capture_passes.json)

juce_add_gui_app(VCA2BCapture
    PRODUCT_NAME "VCA2B Capture"
    COMPANY_NAME "Norcoast Audio"
    BUNDLE_ID "com.norcoast.vca2bcapture"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "VCA2B Capture records the return from your compressor through your audio interface.")
target_sources(VCA2BCapture PRIVATE Capture/App/CaptureApp.cpp)
target_compile_definitions(VCA2BCapture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_USE_FLAC=1)
target_link_libraries(VCA2BCapture PRIVATE VCA2BCaptureData juce::juce_audio_utils juce::juce_dsp
    juce::juce_recommended_config_flags)
