# We link everything statically, so there are no runtime DLLs to copy beside the
# plugin. vcpkg's applocal step looks for an installed bin/ directory that a
# static triplet never creates, fails, and aborts the rest of the post-build --
# including the deploy below, which silently leaves a stale DLL in the mod.
set(VCPKG_APPLOCAL_DEPS OFF)

add_commonlibsse_plugin(DynamicSunExposure
    SOURCES
        Plugin.cpp
        Bake.cpp
        Mesh.cpp
        Provider.cpp
        Tan.cpp
        Settings.cpp
    NAME "DynamicSunExposure"
    AUTHOR "DisizMod"
    VERSION ${PROJECT_VERSION}
    USE_ADDRESS_LIBRARY
)

target_include_directories(DynamicSunExposure PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_precompile_headers(DynamicSunExposure PRIVATE PCH.h)
target_compile_definitions(DynamicSunExposure PRIVATE DSE_VERSION="${PROJECT_VERSION}")

# A PDB for Release too: crash logs are symbolised against it.
target_compile_options(DynamicSunExposure PRIVATE "$<$<CONFIG:Release>:/Zi>")
target_link_options(DynamicSunExposure PRIVATE "$<$<CONFIG:Release>:/DEBUG;/OPT:REF;/OPT:ICF>")

target_link_libraries(DynamicSunExposure PRIVATE d3d11.lib d3dcompiler.lib)

# Deploy as an ordinary MO2 mod so it can be toggled in the load order and
# removed without residue.
set(DSE_DEPLOY_DIR
    "$ENV{LOCALAPPDATA}/ModOrganizer/Skyrim Special Edition/mods/DynamicSunExposure"
    CACHE PATH "Mod folder the built DLL is copied into")

if(DSE_DEPLOY_DIR)
    add_custom_command(TARGET DynamicSunExposure POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${DSE_DEPLOY_DIR}/SKSE/Plugins"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:DynamicSunExposure>" "${DSE_DEPLOY_DIR}/SKSE/Plugins/"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_PDB_FILE:DynamicSunExposure>" "${DSE_DEPLOY_DIR}/SKSE/Plugins/"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
                "${CMAKE_SOURCE_DIR}/dist" "${DSE_DEPLOY_DIR}"
        COMMENT "Deploying DynamicSunExposure.dll to ${DSE_DEPLOY_DIR}")
endif()
