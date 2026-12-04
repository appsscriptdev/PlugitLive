cmake_minimum_required(VERSION 3.22)

project(PlugitLive VERSION 0.2.0 LANGUAGES C CXX OBJC OBJCXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_OSX_ARCHITECTURES "arm64")
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0")

add_subdirectory(third_party/JUCE)

set(PLUGITLIVE_COMMON_DEFS
    JUCE_PLUGINHOST_AU=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_USE_VDSP_FRAMEWORK=1
    JUCE_MODAL_LOOPS_PERMITTED=1
)

# ------------------------------------------------------------------------------
# Core Backend Library (Engine + Plugin Cache)
# ------------------------------------------------------------------------------
add_library(PlugitLiveCore STATIC
    src/engine/ChannelRouting.h
    src/engine/CoreAudioHalDriver.h
    src/engine/CoreAudioHalDriver.mm
    src/engine/LatencyDelayLine.h
    src/engine/LatencyDelayLine.cpp
    src/engine/MasterPlayHead.h
    src/engine/MasterPlayHead.cpp
    src/engine/RealtimeThreadPool.h
    src/engine/RealtimeThreadPool.mm
    src/engine/AudioEngine.h
    src/engine/AudioEngine.cpp
    src/plugins/PluginCacheManager.h
    src/plugins/PluginCacheManager.cpp
    src/midi/MidiController.h
    src/midi/MidiController.cpp
    src/session/SessionManager.h
    src/session/SessionManager.cpp
)

target_include_directories(PlugitLiveCore
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(PlugitLiveCore
    PUBLIC
        ${PLUGITLIVE_COMMON_DEFS}
)

target_compile_options(PlugitLiveCore
    PRIVATE
        $<$<CONFIG:Release>:-O3 -mcpu=native>
        $<$<CONFIG:RelWithDebInfo>:-O2 -mcpu=native>
)

target_link_libraries(PlugitLiveCore
    PUBLIC
        juce::juce_audio_basics
        juce::juce_audio_devices
        juce::juce_audio_formats
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_core
        juce::juce_data_structures
        juce::juce_events
        juce::juce_recommended_config_flags
        "-framework CoreAudio"
        "-framework CoreAudioKit"
        "-framework AudioToolbox"
        "-framework Accelerate"
        "-framework Foundation"
)

# ------------------------------------------------------------------------------
# Out-of-process AU/VST3 Plugin Scanner
# ------------------------------------------------------------------------------
juce_add_console_app(PlugitLiveScanner
    PRODUCT_NAME "PlugitLiveScanner"
)

target_sources(PlugitLiveScanner PRIVATE
    scanner/ScannerMain.cpp
    scanner/ScannerMacHelper.mm
)

target_compile_definitions(PlugitLiveScanner PRIVATE
    ${PLUGITLIVE_COMMON_DEFS}
)

target_link_libraries(PlugitLiveScanner
    PRIVATE
        juce::juce_audio_processors
        juce::juce_gui_basics
        juce::juce_recommended_config_flags
        "-framework AppKit"
        "-framework CoreAudioKit"
        "-framework AudioToolbox"
)

# ------------------------------------------------------------------------------
# Main GUI Application
# ------------------------------------------------------------------------------
juce_add_gui_app(PlugitLive
    PRODUCT_NAME "PlugitLive"
    BUNDLE_ID "com.plugitlive.app"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "PlugitLive requires audio input access to process live audio through AU and VST3 plugins."
    HARDENED_RUNTIME_ENABLED FALSE
)

target_sources(PlugitLive PRIVATE
    src/Main.cpp
    src/ui/LookAndFeel.h
    src/ui/CpuGaugeComponent.h
    src/ui/ChannelDelayGaugeComponent.h
    src/ui/PluginPickerPopup.h
    src/ui/PluginWindow.h
    src/ui/PluginSlotComponent.h
    src/ui/PluginSlotComponent.cpp
    src/ui/ChannelStripComponent.h
    src/ui/ChannelStripComponent.cpp
    src/ui/ChannelRackComponent.h
    src/ui/ChannelRackComponent.cpp
    src/ui/SettingsDialog.h
    src/ui/SettingsDialog.cpp
    src/ui/SetListDialog.h
    src/ui/SetListDialog.cpp
    src/ui/SnapshotDialog.h
    src/ui/SnapshotDialog.cpp
    src/ui/TopBarComponent.h
    src/ui/TopBarComponent.cpp
    src/ui/MainComponent.h
    src/ui/MainComponent.cpp
)

target_compile_definitions(PlugitLive PRIVATE
    ${PLUGITLIVE_COMMON_DEFS}
)

target_compile_options(PlugitLive PRIVATE
    $<$<CONFIG:Release>:-O3 -mcpu=native>
    $<$<CONFIG:RelWithDebInfo>:-O2 -mcpu=native>
)

target_link_libraries(PlugitLive
    PRIVATE
        PlugitLiveCore
        juce::juce_gui_basics
        juce::juce_gui_extra
        juce::juce_audio_utils
        juce::juce_recommended_config_flags
)

add_dependencies(PlugitLive PlugitLiveScanner)

add_custom_command(TARGET PlugitLive POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:PlugitLiveScanner>
        $<TARGET_BUNDLE_CONTENT_DIR:PlugitLive>/MacOS/PlugitLiveScanner
    COMMENT "Embedding PlugitLiveScanner inside PlugitLive.app/Contents/MacOS"
)

# ------------------------------------------------------------------------------
# Backend Unit & Integration Tests
# ------------------------------------------------------------------------------
juce_add_console_app(PlugitLiveTests
    PRODUCT_NAME "PlugitLiveTests"
)

target_sources(PlugitLiveTests PRIVATE
    tests/EngineTests.cpp
)

target_link_libraries(PlugitLiveTests
    PRIVATE
        PlugitLiveCore
        juce::juce_recommended_config_flags
)

add_dependencies(PlugitLiveTests PlugitLiveScanner)

target_compile_definitions(PlugitLiveTests PRIVATE
    PLUGITLIVE_SCANNER_PATH="$<TARGET_FILE:PlugitLiveScanner>"
)
