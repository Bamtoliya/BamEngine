set(EDITOR_ASSET_TOOLS_SOURCES
    "${EDITOR_SOURCE_DIR}/AssetManager/Private/AssetIdentityMetadata.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Private/AssetIdentityMetadataFile.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Private/AssetIdentityIndex.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Private/AssetOutputRedirect.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Private/AssetPathRelocation.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Private/AssetReferenceMove.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Private/AssetReferenceValidator.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Private/SpriteSlicingService.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Importer/Private/TextureMapRole.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Importer/Private/AnimationImporter.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Importer/Private/ShaderImporter.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Importer/Private/SpriteImporter.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Importer/Private/TextureImporter.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Importer/Private/ModelImporter.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Private/ModelImportTask.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Baking/Private/SpriteSheetBaker.cpp"
    "${EDITOR_SOURCE_DIR}/AssetManager/Worker/Private/AssetWorkerHost.cpp"
)

add_library(BamAssetTools STATIC ${EDITOR_ASSET_TOOLS_SOURCES})
set_target_properties(BamAssetTools PROPERTIES
    UNITY_BUILD OFF
    DISABLE_PRECOMPILE_HEADERS ON
    POSITION_INDEPENDENT_CODE ON
    FOLDER "Libraries"
)
target_compile_definitions(BamAssetTools PRIVATE NOMINMAX)
target_include_directories(BamAssetTools
    PUBLIC
        "${EDITOR_SOURCE_DIR}/AssetManager/Public"
        "${EDITOR_SOURCE_DIR}/AssetManager/Importer/Public"
        "${EDITOR_SOURCE_DIR}/AssetManager/Baking/Public"
        "${EDITOR_SOURCE_DIR}/AssetManager/Worker/Public"
    PRIVATE
        "${CMAKE_SOURCE_DIR}/ThirdParty/"
)
# Headless library: do not link imgui, imguizmo, or Editor_Includes.h.
target_link_libraries(BamAssetTools PUBLIC
    BamEngine
    BamTools::ModelConverter
    TextureConverter
    assimp::assimp
)
if(MSVC)
    target_compile_options(BamAssetTools PRIVATE /EHsc /utf-8)
endif()
