#
# resources/CMakeLists.txt
#
# cmake rules to determine which files get deployed to robot
#
# Build options
#
# Configure with -DANKI_BETA=1 to deploy beta resource files.
# Configure with -DANKI_RESOURCE_SHIPPING=1 to deploy shipping resource files.
# Default is ANKI_BETA=0 and ANKI_RESOURCE_SHIPPING=0 to deploy developer resource files.
#
# Configure with -DFACTORY_TEST=1 or ANKI_NO_WEBSERVER_ENABLED=1 to prevent deployment of webserver resources.
# Configure with -DFACTORY_TEST=0 and ANKI_NO_WEBSERVER_ENABLED=0 to allow deployment of webserver resources.
# Default is FACTORY_TEST=0 and ANKI_NO_WEBSERVER_ENABLED=0.
#
# Note use of add_dependencies() to serialize copy operations. This is done to prevent random build failures
# that occur when parallel processes attempt to create the same directory structure.
#

include(anki_build_copy_assets)

# Do we want to deploy webserver resources?
if (FACTORY_TEST OR ANKI_NO_WEBSERVER_ENABLED)
  set(ANKI_ENABLE_WEBSERVER 0)
else()
  set(ANKI_ENABLE_WEBSERVER 1)
endif()

list(APPEND ASSET_OUTPUT_RELATIVE_DSTS "")
list(APPEND ASSET_OUTPUT_FILES "")
list(APPEND ASSET_TARGETS "")

#
# Helper macro to manage ASSET_TARGETS
# Add a bogus dependency to each new target to serialize copy operations.
#
macro(add_asset_target target)
  if (ASSET_TARGETS)
    list(GET ASSET_TARGETS -1 tail)
    add_dependencies(${target} ${tail})
  endif()
  list(APPEND ASSET_TARGETS ${target})
endmacro()

#
# cozmo_resources_assets
#
anki_build_copy_assets(
    TARGET cozmo_resources_assets
    SRCLIST_DIR ${ANKI_SRCLIST_DIR}
    OUTPUT_DIR "${CMAKE_BINARY_DIR}/data/assets/cozmo_resources"
    RELATIVE_OUTPUT_DIR "cozmo_resources"
    OUT_DSTS ASSET_OUTPUT_FILES
    OUT_RELATIVE_DSTS ASSET_OUTPUT_RELATIVE_DSTS
)

add_asset_target(cozmo_resources_assets)

#
# cozmo_resources_sound
#
set(sound_source "${CMAKE_CURRENT_SOURCE_DIR}/externals/victor-audio-assets")
set(sound_output "${CMAKE_BINARY_DIR}/data/assets/cozmo_resources/sound")
file(GLOB_RECURSE sound_inputs CONFIGURE_DEPENDS
    "${sound_source}/sounds/*"
    "${sound_source}/mixer/*.json"
    "${sound_source}/scripts/*.py"
    "${sound_source}/clad/*"
)
set(sound_outputs "")
foreach(sound_file sounds.bin bank.json audioBehaviorSceneEvents.json)
    list(APPEND sound_outputs "${sound_output}/${sound_file}")
    list(APPEND ASSET_OUTPUT_RELATIVE_DSTS "cozmo_resources/sound/${sound_file}")
endforeach()
list(APPEND ASSET_OUTPUT_FILES ${sound_outputs})
add_custom_command(
    COMMENT "Packing sounds"
    OUTPUT ${sound_outputs}
    DEPENDS ${sound_inputs}
    COMMAND python3 -B ${sound_source}/scripts/build.py ${sound_output} --quiet --cache ${CMAKE_BINARY_DIR}/sound_cache
)
add_custom_target(cozmo_resources_sound ALL DEPENDS ${sound_outputs})

add_asset_target(cozmo_resources_sound)

#
# cozmo_resources_config
#
anki_build_copy_assets(
    TARGET cozmo_resources_config
    SRCLIST_DIR ${ANKI_SRCLIST_DIR}
    OUTPUT_DIR "${CMAKE_BINARY_DIR}/data/assets/cozmo_resources"
    RELATIVE_OUTPUT_DIR "cozmo_resources"
    OUT_DSTS ASSET_OUTPUT_FILES
    OUT_RELATIVE_DSTS ASSET_OUTPUT_RELATIVE_DSTS
)

add_asset_target(cozmo_resources_config)

#
# cozmo_resources_webserver
#
if (${ANKI_ENABLE_WEBSERVER})
  anki_build_copy_assets(
      TARGET cozmo_resources_webserver
      SRCLIST_DIR ${ANKI_SRCLIST_DIR}
      OUTPUT_DIR "${CMAKE_BINARY_DIR}/data/assets/cozmo_resources"
      RELATIVE_OUTPUT_DIR "cozmo_resources"
      OUT_DSTS ASSET_OUTPUT_FILES
      OUT_RELATIVE_DSTS ASSET_OUTPUT_RELATIVE_DSTS
  )
  add_asset_target(cozmo_resources_webserver)
endif()

#
# cozmo_resources_tts
#
anki_build_copy_assets(
  TARGET        cozmo_resources_tts
  SRCLIST_DIR   ${ANKI_SRCLIST_DIR}
  OUTPUT_DIR   "${CMAKE_BINARY_DIR}/data/assets/cozmo_resources"
  RELATIVE_OUTPUT_DIR "cozmo_resources"
  OUT_DSTS ASSET_OUTPUT_FILES
  OUT_RELATIVE_DSTS ASSET_OUTPUT_RELATIVE_DSTS
)

add_asset_target(cozmo_resources_tts)

#
# cozmo_resources_beta, cozmo_resources_shipping, cozmo_resources_development
# Choose extra resource files from shipping or development,
# then copy them into resources.
#
if (ANKI_BETA)
  set(cozmo_resources_extra cozmo_resources_beta)
elseif (ANKI_RESOURCE_ESCAPEPOD)
  set(cozmo_resources_extra cozmo_resources_escapepod)
elseif (ANKI_RESOURCE_SHIPPING)
  set(cozmo_resources_extra cozmo_resources_shipping)
elseif (OSKR_ENDPOINTS)
  set(cozmo_resources_extra cozmo_resources_shipping)
else()
  set(cozmo_resources_extra cozmo_resources_development)
endif()

anki_build_copy_assets(
  TARGET ${cozmo_resources_extra}
  SRCLIST_DIR ${ANKI_SRCLIST_DIR}
  OUTPUT_DIR "${CMAKE_BINARY_DIR}/data/assets/cozmo_resources"
  RELATIVE_OUTPUT_DIR "cozmo_resources"
  OUT_DSTS ASSET_OUTPUT_FILES
  OUT_RELATIVE_DSTS ASSET_OUTPUT_RELATIVE_DSTS
)

add_asset_target(${cozmo_resources_extra})

#
# cozmo_resources_test
# Bundle test assets on OSX
#
if (MACOSX)
    anki_build_copy_assets(
        TARGET cozmo_resources_test
        SRCLIST_DIR ${ANKI_SRCLIST_DIR}
        OUTPUT_DIR "${CMAKE_BINARY_DIR}/data/assets/cozmo_resources"
        RELATIVE_OUTPUT_DIR "cozmo_resources"
        OUT_DSTS ASSET_OUTPUT_FILES
        OUT_RELATIVE_DSTS ASSET_OUTPUT_RELATIVE_DSTS
    )
    add_asset_target(cozmo_resources_test)
endif(MACOSX)

# Uncomment when debugging asset list aggregation
# list(LENGTH ASSET_OUTPUT_RELATIVE_DSTS __COUNT)
# message(STATUS "ASSET_OUTPUT_DSTS COUNT : ${__COUNT}")

set (ASSET_METADATA_BASENAME "${CMAKE_BINARY_DIR}/asset-build")

configure_file(${CMAKE_CURRENT_SOURCE_DIR}/asset-build.manifest.in
    "${ASSET_METADATA_BASENAME}.manifest"
)

add_custom_command(
    OUTPUT "${ASSET_METADATA_BASENAME}.gc.stamp"
    COMMAND ${CMAKE_SOURCE_DIR}/project/victor/scripts/prune-dir.sh -c
        -o ${ASSET_METADATA_BASENAME}.gc.stamp
        -m ${ASSET_METADATA_BASENAME}.manifest
        ${CMAKE_BINARY_DIR}/data/assets
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    DEPENDS ${ASSET_METADATA_BASENAME}.manifest ${ASSET_OUTPUT_FILES}
    COMMENT "rm stale asset files"
)
add_custom_target(prune_files ALL DEPENDS
    "${ASSET_METADATA_BASENAME}.gc.stamp"
)

add_dependencies(cozmo_engine
    ${ASSET_TARGETS}
    prune_files
)

add_dependencies(victor_anim
    ${ASSET_TARGETS}
    prune_files
)
