cmake_minimum_required(VERSION 3.21)
project(openskp_core_tests LANGUAGES CXX C)

set(OPENSKP_PLUGIN_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../OpenSKP/Source")
set(OPENSKP_CORE_DIR "${OPENSKP_PLUGIN_SOURCE}/OpenSKPCore")
set(OPENSKP_THIRDPARTY_DIR "${OPENSKP_PLUGIN_SOURCE}/ThirdParty")

# Keep CMake's file lists in lockstep with what UnrealBuildTool compiles in OpenSKPCore.
file(GLOB OPENSKP_CORE_OWN_SOURCES
  CONFIGURE_DEPENDS
  "${OPENSKP_CORE_DIR}/Private/*.cpp"
)

file(GLOB OPENSKP_THIRDPARTY_UNITS
  CONFIGURE_DEPENDS
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/*.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/*.c"
)

if(MSVC)
  set_source_files_properties(${OPENSKP_CORE_OWN_SOURCES} PROPERTIES COMPILE_OPTIONS "/W4")
else()
  set_source_files_properties(${OPENSKP_CORE_OWN_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
endif()

option(
  OPENSKP_CORE_SHARED
  "Build OpenSKPCore as a shared library with hidden default visibility (matching Unreal on Linux)"
  OFF
)

if(OPENSKP_CORE_SHARED)
  add_library(OpenSKPCore SHARED
    ${OPENSKP_CORE_OWN_SOURCES}
    ${OPENSKP_THIRDPARTY_UNITS}
  )
  target_compile_definitions(OpenSKPCore
    PRIVATE OPENSKPCORE_API=DLLEXPORT
    INTERFACE OPENSKPCORE_API=DLLIMPORT
  )
  set_target_properties(OpenSKPCore PROPERTIES
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
  )
else()
  add_library(OpenSKPCore STATIC
    ${OPENSKP_CORE_OWN_SOURCES}
    ${OPENSKP_THIRDPARTY_UNITS}
  )
endif()

target_compile_features(OpenSKPCore PUBLIC cxx_std_17)

target_include_directories(OpenSKPCore
  PUBLIC
    "${OPENSKP_CORE_DIR}/Public"
  PRIVATE
    "${OPENSKP_THIRDPARTY_DIR}/openskp/include"
    "${OPENSKP_THIRDPARTY_DIR}/openskp/src"
    "${OPENSKP_CORE_DIR}/Private/ThirdPartyGenerated"
    "${OPENSKP_THIRDPARTY_DIR}/miniz"
    "${OPENSKP_THIRDPARTY_DIR}/openskp/third_party/stb"
)

target_compile_definitions(OpenSKPCore PUBLIC OPENSKP_STATIC_DEFINE)
if(MSVC)
  target_compile_definitions(OpenSKPCore PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

enable_testing()

add_executable(core_tests core_tests.cpp)
target_link_libraries(core_tests PRIVATE OpenSKPCore)
target_include_directories(core_tests SYSTEM PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
  "${OPENSKP_THIRDPARTY_DIR}/openskp/include"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyGenerated"
)
target_compile_options(core_tests PRIVATE
  $<$<CXX_COMPILER_ID:MSVC>:/W4>
  $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
)
target_compile_definitions(core_tests PRIVATE
  OPENSKP_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/.."
)

add_test(NAME garden_studio_plan COMMAND core_tests garden_studio_plan)
add_test(NAME garden_studio_triangle_winding COMMAND core_tests garden_studio_triangle_winding)
add_test(NAME material_naming_d20 COMMAND core_tests material_naming_d20)
add_test(NAME front_and_back_faces COMMAND core_tests front_and_back_faces)
add_test(NAME nested_and_mirrored_plans COMMAND core_tests nested_and_mirrored_plans)
add_test(NAME tags_and_hidden_things COMMAND core_tests tags_and_hidden_things)
add_test(NAME reimport_determinism COMMAND core_tests reimport_determinism)
add_test(NAME damaged_files COMMAND core_tests damaged_files)
add_test(NAME names_and_damaged_files COMMAND core_tests names_and_damaged_files)
add_test(NAME far_origin_mesh_origin COMMAND core_tests far_origin_mesh_origin)
add_test(NAME placement_ids COMMAND core_tests placement_ids)
add_test(NAME skewed_parts COMMAND core_tests skewed_parts)
add_test(NAME scenes_as_cameras COMMAND core_tests scenes_as_cameras)
add_test(NAME actor_attributes COMMAND core_tests actor_attributes)
add_test(NAME all_test_models COMMAND core_tests all_test_models)
