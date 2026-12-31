cmake_minimum_required(VERSION 3.10)

project(anki_audio)

list(APPEND CMAKE_MODULE_PATH
  ${CMAKE_CURRENT_SOURCE_DIR}/cmake
)

# sadly... these seem to be ignored by the cmake android toolchain
set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 99)

include(anki_build_cxx_compile_options)
include(anki_build_cxx_compile_definitions)
include(anki_build_strip)

if (NOT TARGET util)
  # get path to anki-util and use it below
  add_subdirectory(../../lib/util "${CMAKE_BINARY_DIR}/util")
endif()

if (NOT TARGET clad)
  # get path to message-buffers
  add_subdirectory(../../tools/message-buffers "${CMAKE_BINARY_DIR}/message-buffers")
endif()

#
# Krotos Vocoder plugin
#
add_subdirectory("plugins/krotosVocoder")


#
# audioEngine
#

set(AUDIO_ENGINE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/source/engine)

add_library(audio_engine
  ${AUDIO_ENGINE_DIR}/audioCallback.cpp
  ${AUDIO_ENGINE_DIR}/audioEngineController.cpp
  ${AUDIO_ENGINE_DIR}/audioScene.cpp
  ${AUDIO_ENGINE_DIR}/musicConductor.cpp
  ${AUDIO_ENGINE_DIR}/audioTools/audioWaveFileReader.cpp
  ${AUDIO_ENGINE_DIR}/audioTools/streamingWaveDataInstance.cpp
  ${AUDIO_ENGINE_DIR}/plugins/akAlsaSinkPlugIn.cpp
  ${AUDIO_ENGINE_DIR}/plugins/ankiPluginInterface.cpp
  ${AUDIO_ENGINE_DIR}/plugins/streamingWavePortalPlugIn.cpp
  ${AUDIO_ENGINE_DIR}/sound/filter.cpp
  ${AUDIO_ENGINE_DIR}/sound/soundBank.cpp
  ${AUDIO_ENGINE_DIR}/sound/soundEngineComponent.cpp
  ${AUDIO_ENGINE_DIR}/sound/soundMixer.cpp
  ${AUDIO_ENGINE_DIR}/sound/speaker.cpp
)

set(KROTOS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/plugins/krotosVocoder/Source)
set_source_files_properties(${AUDIO_ENGINE_DIR}/sound/filter.cpp PROPERTIES COMPILE_DEFINITIONS ORBIS)

target_include_directories(audio_engine
  PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  PRIVATE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/source>
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../simulator/bridge>
  $<BUILD_INTERFACE:${KROTOS_DIR}>
  $<BUILD_INTERFACE:${KROTOS_DIR}/KrotosDSP>
  $<BUILD_INTERFACE:${KROTOS_DIR}/PitchTracking>
  $<BUILD_INTERFACE:${KROTOS_DIR}/PitchTracking/audio-analysis-framework>
  $<BUILD_INTERFACE:${KROTOS_DIR}/PitchTracking/audio-analysis-framework/libraries>
  $<BUILD_INTERFACE:${KROTOS_DIR}/PitchTracking/PitchTrackingAlgorithms>
  $<BUILD_INTERFACE:${KROTOS_DIR}/Vocoder>
  $<BUILD_INTERFACE:${KROTOS_DIR}/VocoderFX>
)

target_compile_definitions(audio_engine
  PRIVATE
  ${ANKI_BUILD_CXX_COMPILE_DEFINITIONS}
)

target_compile_options(audio_engine
  PRIVATE
  ${ANKI_BUILD_CXX_COMPILE_OPTIONS}
)

anki_build_target_license(audio_engine "ANKI" "Commercial")

set(PLATFORM_LIBS "")

if(ANDROID)
  set(PLATFORM_LIBS
      OpenSLES
      android
  )
elseif(VICOS)
  set(PLATFORM_LIBS
      log
      dl
  )
elseif(MACOSX)
  find_library(CORE_FOUNDATION CoreFoundation)
  find_library(AUDIO_TOOLBOX AudioToolbox)
  find_library(CORE_AUDIO CoreAudio)
  find_library(AUDIO_UNIT AudioUnit)
  set(PLATFORM_LIBS
      ${CORE_FOUNDATION}
      ${AUDIO_TOOLBOX}
      ${CORE_AUDIO}
      ${AUDIO_UNIT}
  )
endif()

set(AUDIO_ENGINE_LIBS
  krotos_vocoder
  clad
  util
  asound
  jsoncpp
  ${PLATFORM_LIBS}
)

target_link_libraries(audio_engine
  PRIVATE
  ${AUDIO_ENGINE_LIBS}
)

anki_build_strip(TARGET audio_engine)


#
# Audio Multiplexer lib for Engine
#

add_library(audio_multiplexer_engine
  STATIC
  ${AUDIO_ENGINE_DIR}/audioTypeTranslator.cpp
  ${AUDIO_ENGINE_DIR}/multiplexer/audioCladMessageHelper.cpp
  ${AUDIO_ENGINE_DIR}/multiplexer/audioMultiplexer.cpp
  ${AUDIO_ENGINE_DIR}/multiplexer/audioMuxClient.cpp
  ${AUDIO_ENGINE_DIR}/multiplexer/audioMuxInput.cpp
)

target_compile_options(audio_multiplexer_engine
  PRIVATE
  ${ANKI_BUILD_CXX_COMPILE_OPTIONS}
)

target_compile_definitions(audio_multiplexer_engine
  PRIVATE
  ${ANKI_BUILD_CXX_COMPILE_DEFINITIONS}
)

target_include_directories(audio_multiplexer_engine
  PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  PRIVATE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/source>
)

target_link_libraries(audio_multiplexer_engine
  clad
  util
  audio_engine
  engine_clad
)

anki_build_target_license(audio_multiplexer_engine "ANKI")

anki_build_strip(TARGET audio_multiplexer_engine)


#
# Audio Multiplexer lib for Robot
#

add_library(audio_multiplexer_robot
  STATIC
  ${AUDIO_ENGINE_DIR}/audioTypeTranslator.cpp
  ${AUDIO_ENGINE_DIR}/multiplexer/audioMultiplexer.cpp
  ${AUDIO_ENGINE_DIR}/multiplexer/audioMuxClient.cpp
  ${AUDIO_ENGINE_DIR}/multiplexer/audioMuxInput.cpp
)

target_compile_options(audio_multiplexer_robot
  PRIVATE
  ${ANKI_BUILD_CXX_COMPILE_OPTIONS}
)

target_compile_definitions(audio_multiplexer_robot
  PRIVATE
  ${ANKI_BUILD_CXX_COMPILE_DEFINITIONS}
)

target_include_directories(audio_multiplexer_robot
  PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  PRIVATE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/source>
)

target_link_libraries(audio_multiplexer_robot
  clad
  util
  audio_engine
  robot_clad
)

anki_build_target_license(audio_multiplexer_robot "ANKI")

anki_build_strip(TARGET audio_multiplexer_robot)
