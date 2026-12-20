# H3000/H3500 compatible plugin (AU, VST3 and a standalone app) for macOS.
# Build: see BUILD.md. JUCE is downloaded by CMake on the first configure.
cmake_minimum_required(VERSION 3.22)
project(H3500Plugin VERSION 0.2.1 LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Oldest macOS to run on")

include(FetchContent)
FetchContent_Declare(JUCE
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG 8.0.17-security   # last JUCE 8 release (security fixes); the code uses the JUCE 8 WebView API
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(H3500
  COMPANY_NAME "Tranilaudio"
  BUNDLE_ID "com.tranilaudio.h3500compatible"
  PLUGIN_MANUFACTURER_CODE Wtrh   # keep: Logic identifies the plugin by these two codes (projects keep finding it)
  PLUGIN_CODE H35c
  PRODUCT_NAME "H3500 compatible"
  DESCRIPTION "H3000/H3500 compatible effects unit (your own ROMs)"
  FORMATS AU VST3 Standalone
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT TRUE
  NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS TRUE
  NEEDS_WEB_BROWSER TRUE
  COPY_PLUGIN_AFTER_BUILD TRUE
  AU_MAIN_TYPE kAudioUnitType_MusicEffect
  VST3_CATEGORIES Fx Delay Reverb Pitch)

juce_add_binary_data(H3500Data SOURCES resources/H3500_editor.html)

target_sources(H3500 PRIVATE Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_compile_features(H3500 PRIVATE cxx_std_17)
target_include_directories(H3500 PRIVATE core)
target_compile_definitions(H3500 PUBLIC
  JUCE_WEB_BROWSER=1
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(H3500
  PRIVATE H3500Data juce::juce_audio_utils juce::juce_gui_extra
  PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
