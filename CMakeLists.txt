cmake_minimum_required(VERSION 3.25)
project(AblautPlugin VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# The LiveKit SDK is a release build with the dynamic CRT; match it.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

if(NOT WIN32)
  message(FATAL_ERROR "This plugin targets vMix on Windows x64 only.")
endif()

set(JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/JUCE" CACHE PATH "JUCE source checkout")
set(LIVEKIT_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/livekit-sdk/livekit-sdk-windows-x64-1.13.2"
    CACHE PATH "Unpacked livekit-sdk-windows-x64 release")

add_subdirectory(${JUCE_DIR} JUCE EXCLUDE_FROM_ALL)
find_package(LiveKit REQUIRED CONFIG PATHS "${LIVEKIT_SDK_DIR}/lib/cmake/LiveKit" NO_DEFAULT_PATH)

# --- Bridge DLL: the only module that links LiveKit -------------------------
add_library(ablaut_bridge SHARED bridge/ablaut_bridge.cpp bridge/ablaut_bridge.h)
target_link_libraries(ablaut_bridge PRIVATE LiveKit::livekit)
target_compile_definitions(ablaut_bridge PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)

set(ABLAUT_RUNTIME_DLLS
    "$<TARGET_FILE:ablaut_bridge>"
    "${LIVEKIT_SDK_DIR}/bin/livekit.dll"
    "${LIVEKIT_SDK_DIR}/bin/livekit_ffi.dll")

# --- Plugin -----------------------------------------------------------------
juce_add_plugin(Ablaut
    COMPANY_NAME "ablaut"
    BUNDLE_ID "org.ablaut.vmix"
    PLUGIN_MANUFACTURER_CODE Ablt
    PLUGIN_CODE Abvm
    PRODUCT_NAME "Ablaut"
    FORMATS VST3 Standalone
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    VST3_CATEGORIES Fx Network
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/resources/ablaut-logo.png"
    COPY_PLUGIN_AFTER_BUILD FALSE)

juce_add_binary_data(AblautAssets SOURCES resources/ablaut-mark.png)

target_sources(Ablaut PRIVATE
    plugin/PluginProcessor.cpp
    plugin/PluginEditor.cpp
    plugin/AblautClient.cpp
    plugin/AblautLane.cpp
    plugin/BridgeLoader.cpp)

target_include_directories(Ablaut PRIVATE bridge)

target_compile_definitions(Ablaut PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_ASIO=1)  # bundled ASIO SDK header, used under its GPLv3 option

target_link_libraries(Ablaut
    PRIVATE
        AblautAssets
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

add_dependencies(Ablaut ablaut_bridge)

# The bridge and LiveKit DLLs sit next to the plugin binary inside the bundle
# (Ablaut.vst3/Contents/x86_64-win/) and next to the standalone exe.
foreach(fmt VST3 Standalone)
  add_dependencies(Ablaut_${fmt} ablaut_bridge)
  add_custom_command(TARGET Ablaut_${fmt} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ABLAUT_RUNTIME_DLLS} "$<TARGET_FILE_DIR:Ablaut_${fmt}>"
      VERBATIM)
endforeach()

# --- Smoke test for the bridge loading path ----------------------------------
add_executable(bridge_smoke tests/bridge_smoke.cpp)

# --- Renders the plugin window to PNG for a visual check -----------------------
add_executable(editor_snapshot tests/editor_snapshot.cpp)
target_link_libraries(editor_snapshot PRIVATE Ablaut)
target_include_directories(editor_snapshot PRIVATE $<TARGET_PROPERTY:Ablaut,INCLUDE_DIRECTORIES>)
target_compile_definitions(editor_snapshot PRIVATE $<TARGET_PROPERTY:Ablaut,COMPILE_DEFINITIONS>)

# --- Companion app: the same engine as a Windows tray app ------------------------
set(ABLAUT_COMPANION_RC "${CMAKE_CURRENT_BINARY_DIR}/companion.rc")
file(WRITE "${ABLAUT_COMPANION_RC}" "1 ICON \"${CMAKE_CURRENT_SOURCE_DIR}/resources/ablaut.ico\"\n")
add_executable(AblautCompanion WIN32 companion/Main.cpp companion/Wasapi.cpp "${ABLAUT_COMPANION_RC}")
set_target_properties(AblautCompanion PROPERTIES
    OUTPUT_NAME "Ablaut Companion"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Ablaut_artefacts/$<CONFIG>/Companion")
target_link_libraries(AblautCompanion PRIVATE Ablaut AblautAssets ole32)
target_include_directories(AblautCompanion PRIVATE $<TARGET_PROPERTY:Ablaut,INCLUDE_DIRECTORIES>)
target_compile_definitions(AblautCompanion PRIVATE $<TARGET_PROPERTY:Ablaut,COMPILE_DEFINITIONS>)
add_dependencies(AblautCompanion ablaut_bridge)
add_custom_command(TARGET AblautCompanion POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ABLAUT_RUNTIME_DLLS} "$<TARGET_FILE_DIR:AblautCompanion>"
    VERBATIM)
