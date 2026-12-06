cmake_minimum_required(VERSION 3.21)
project(openskp_core_tests LANGUAGES CXX C)

set(OPENSKP_PLUGIN_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../OpenSKP/Source")
set(OPENSKP_CORE_DIR "${OPENSKP_PLUGIN_SOURCE}/OpenSKPCore")
set(OPENSKP_THIRDPARTY_DIR "${OPENSKP_PLUGIN_SOURCE}/ThirdParty")

# Exact third-party translation units compiled by OpenSKPCore (SPEC section 13).
# Left out: glb.cpp, instanced_glb.cpp, fragments_export.cpp, and wasm_api.cpp.
set(OPENSKP_THIRDPARTY_UNITS
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_codegen.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_core.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_create.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_curves.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_dxf_export.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_earcut.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_edit.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_errors.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_face_groups.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_geometry.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_glb_textures.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_ifc_export.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_instanced_scene.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_json_export.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_legacy.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_model.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_obj_export.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_observability.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_pages_dimensions.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_parser.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_ply_export.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_scene.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_stl_export.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_tlv.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_transforms.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_triangulator.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/openskp_vff.cpp"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/tp_miniz.c"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/tp_miniz_tdef.c"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/tp_miniz_tinfl.c"
  "${OPENSKP_CORE_DIR}/Private/ThirdPartyUnits/tp_miniz_zip.c"
)

set(OPENSKP_CORE_OWN_SOURCES
  "${OPENSKP_CORE_DIR}/Private/SceneSummary.cpp"
)

if(MSVC)
  set_source_files_properties(${OPENSKP_CORE_OWN_SOURCES} PROPERTIES COMPILE_OPTIONS "/W4")
else()
  set_source_files_properties(${OPENSKP_CORE_OWN_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
endif()

add_library(OpenSKPCore STATIC
  ${OPENSKP_CORE_OWN_SOURCES}
  ${OPENSKP_THIRDPARTY_UNITS}
)

target_compile_features(OpenSKPCore PUBLIC cxx_std_17)

target_include_directories(OpenSKPCore
  PUBLIC
    "${OPENSKP_CORE_DIR}/Public"
  PRIVATE
    "${OPENSKP_THIRDPARTY_DIR}/openskp/include"
    "${OPENSKP_THIRDPARTY_DIR}/openskp/src"
    "${OPENSKP_CORE_DIR}/Private/ThirdPartyGenerated"
    "${OPENSKP_THIRDPARTY_DIR}/miniz"
    "${OPENSKP_THIRDPARTY_DIR}/stb"
)

target_compile_definitions(OpenSKPCore PRIVATE OPENSKP_STATIC_DEFINE)
if(MSVC)
  target_compile_definitions(OpenSKPCore PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

enable_testing()

add_executable(core_tests core_tests.cpp)
target_link_libraries(core_tests PRIVATE OpenSKPCore)
target_compile_options(core_tests PRIVATE
  $<$<CXX_COMPILER_ID:MSVC>:/W4>
  $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>
)
target_compile_definitions(core_tests PRIVATE
  OPENSKP_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/.."
)

add_test(NAME garden_studio_meshes COMMAND core_tests)
