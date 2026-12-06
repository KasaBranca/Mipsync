include("${CMAKE_SOURCE_DIR}/cmake/EmbedEditorIcons.cmake")
embed_editor_icons("${CMAKE_SOURCE_DIR}/resources/icons/ui"
    "${CMAKE_BINARY_DIR}/generated/EditorIconSvgs.h")
embed_editor_icons("${CMAKE_SOURCE_DIR}/resources/icons/assets"
    "${CMAKE_BINARY_DIR}/generated/EditorAssetIconSvgs.h" EditorAssetIconSvg)
embed_editor_icons("${CMAKE_SOURCE_DIR}/resources/icons/components"
    "${CMAKE_BINARY_DIR}/generated/EditorComponentIconSvgs.h" EditorComponentIconSvg)

add_library(MipsyncAssetFiles STATIC core/AssetFiles.cpp)
add_library(MipsyncSkinnedSurfaceReduction STATIC
    mips/SkinnedSurfaceReduction.cpp
    ${CMAKE_SOURCE_DIR}/extern/meshoptimizer/allocator.cpp
    ${CMAKE_SOURCE_DIR}/extern/meshoptimizer/indexgenerator.cpp
    ${CMAKE_SOURCE_DIR}/extern/meshoptimizer/simplifier.cpp)
target_compile_features(MipsyncSkinnedSurfaceReduction PUBLIC cxx_std_20)
target_include_directories(MipsyncSkinnedSurfaceReduction PRIVATE
    ${CMAKE_SOURCE_DIR}/extern/meshoptimizer)
add_executable(MipsyncSkinnedSurfaceReductionTests
    ${CMAKE_SOURCE_DIR}/tests/SkinnedSurfaceReductionTests.cpp)
target_include_directories(MipsyncSkinnedSurfaceReductionTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(MipsyncSkinnedSurfaceReductionTests PRIVATE MipsyncSkinnedSurfaceReduction)
add_test(NAME MipsyncSkinnedSurfaceReduction COMMAND MipsyncSkinnedSurfaceReductionTests)
target_compile_features(MipsyncAssetFiles PUBLIC cxx_std_20)
target_link_libraries(MipsyncAssetFiles PUBLIC nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(MipsyncAssetFiles PUBLIC bcrypt)
endif()

# Engine sources are explicit so temporary/generated .cpp files cannot become
# part of a release merely by appearing under src/.
set(MIPSYNC_ENGINE_SOURCES
    animation/AnimatorControllerIO.cpp
    animation/AnimatorRuntime.cpp
    animation/SkeletalModel.cpp
    animation/SkinnedMesh.cpp
    assets/AssetManager.cpp
    assets/AssetThumbnail.cpp
    assets/BuiltinAssets.cpp
    assets/Material.cpp
    audio/AudioDecoder.cpp
    audio/MemoryAudioVoice.cpp
    audio/AudioSystem.cpp
    audio/MidiFile.cpp
    audio/Ps1VagEncoder.cpp
    renderer/ProjectRenderer.cpp
    bootstrap/AgentIntegration.cpp
    bootstrap/ProjectBootstrap.cpp
    build/BuildManifest.cpp
    build/PlayerBuild.cpp
    command/CommandExecutor.cpp
    command/CommandLine.cpp
    command/CommandRegistry.cpp
    command/CommandTypes.cpp
    command/CoreCommands.cpp
    command/EditorCommandHost.cpp
    command/IpcTransport.cpp
    command/ResultRenderer.cpp
    command/SymbolRegistry.cpp
    core/BootSplash.cpp
    core/PlayLoadingProcess.cpp
    core/Engine.cpp
    core/Input.cpp
    core/Log.cpp
    core/OsFileDrop.cpp
    core/RuntimePaths.cpp
    core/Time.cpp
    core/Win32AppIcon.cpp
    core/Window.cpp
    editor/AssetBrowserPanel.cpp
    editor/EditorAnimationWindow.cpp
    editor/EditorAnimatorControllerInspector.cpp
    editor/EditorAnimatorDebug.cpp
    editor/EditorAnimatorGraph.cpp
    editor/EditorSlider.cpp
    editor/EditorGameView.cpp
    editor/EditorCanvasView.cpp
    editor/EditorExtensions.cpp
    editor/EditorDropdown.cpp
    editor/EditorMenu.cpp
    editor/EditorComponentPicker.cpp
    editor/EditorPreferences.cpp
    editor/EditorApp.cpp
    editor/EditorApp.SceneView.cpp
    editor/EditorAssetIcons.cpp
    editor/EditorBuildSettings.cpp
    editor/EditorCameraGizmo.cpp
    editor/EditorOrientationGizmo.cpp
    editor/EditorTerrainBrush.cpp
    editor/EditorCanvasGizmo.cpp
    editor/EditorColliderGizmo.cpp
    editor/EditorIcons.cpp
    editor/EditorIconSet.cpp
    editor/EditorLightGizmo.cpp
    editor/EditorRectTransformGizmo.cpp
    editor/EditorSceneCamera.cpp
    editor/EditorSceneFraming.cpp
    editor/EditorTheme.cpp
    editor/EditorUISnap.cpp
    editor/EditorUndoStack.cpp
    editor/GameViewSettings.cpp
    editor/MipsEditorIntegration.cpp
    editor/Raycast.cpp
    game/GameSave.cpp
    hub/HubApp.cpp
    main.cpp
    mips/AstPrinter.cpp
    mips/Bytecode.cpp
    mips/Compiler.cpp
    mips/Lexer.cpp
    mips/MipsPhysicsEvents.cpp
    mips/MipsRuntime.cpp
    mips/MipsSceneSnapshot.cpp
    mips/MipsScriptLoader.cpp
    mips/MipsTest.cpp
    mips/Parser.cpp
    mips/PS1Export.cpp
    mips/PS1SceneExport.cpp
    mips/PS1TextureExport.cpp
    mips/Token.cpp
    mips/VM.cpp
    scripting/CScript.cpp
    scripting/CScriptHost.cpp
    physics/ColliderUtils.cpp
    physics/PhysicsWorld.cpp
    project/Project.cpp
    ps1/Ps1Build.cpp
    ps1/Ps1BuildStatus.cpp
    ps1/BootLogo.cpp
    ps1/Ps1EditorPrefs.cpp
    ps1/Ps1EmulatorArgs.cpp
    ps1/Ps1Runner.cpp
    ps1/Ps1Toolchain.cpp
    renderer/Camera.cpp
    renderer/Framebuffer.cpp
    renderer/Mesh.cpp
    renderer/Renderer.cpp
    renderer/Shader.cpp
    renderer/Texture.cpp
    rhi/D3D12Context.cpp
    rhi/Gfx.cpp
    rhi/GfxImGui.cpp
    scene/Scene.cpp
    scene/Transform.cpp
    scene/SceneIO.cpp
    scene/SceneUI.cpp
    ui/RectTransform.cpp
    ui/UICanvasLayout.cpp
    ui/UILayout.cpp
    ui/BitmapFont.cpp
    ui/FontAtlasCache.cpp
    ui/UIRenderer.cpp
    ui/Mui.cpp
    ui/MuiScene.cpp
)

# GPL-2.0-or-later: the Emulator panel, which drives the bundled PCSX-Redux
# fork. Only the editor links these; the PC game player (MipsyncPlayer,
# below) is built from the MIT-licensed sources alone.
set(MIPSYNC_EDITOR_GPL_SOURCES
    editor/EditorEmulatorPanel.cpp
    editor/EmulatorBridge.cpp
)

add_executable(MipsyncEngine ${MIPSYNC_ENGINE_SOURCES} ${MIPSYNC_EDITOR_GPL_SOURCES})

# The PS1 runtime's physics, compiled for the editor so play mode collides
# exactly as the PS1 build does (see physics/PhysicsWorld.cpp).
set(MIPSYNC_PS1_RUNTIME_DIR ${PROJECT_SOURCE_DIR}/templates/ps1/starter/runtime)
add_library(MipsyncPs1Physics STATIC
    ${MIPSYNC_PS1_RUNTIME_DIR}/physics.c
    ${MIPSYNC_PS1_RUNTIME_DIR}/fixedp.c)
target_compile_definitions(MipsyncPs1Physics PUBLIC MIPSYNC_HOST_PHYSICS=1)
set_target_properties(MipsyncPs1Physics PROPERTIES C_STANDARD 99)
target_link_libraries(MipsyncEngine PRIVATE MipsyncPs1Physics)

set(MIPSYNC_COMMAND_SOURCES
    renderer/ProjectRenderer.cpp
    bootstrap/AgentIntegration.cpp
    command/CommandTypes.cpp
    command/CommandRegistry.cpp
    command/SymbolRegistry.cpp
    command/CommandExecutor.cpp
    command/CommandLine.cpp
    command/ResultRenderer.cpp
    command/IpcTransport.cpp
    command/CoreCommands.cpp
    mips/Token.cpp
    mips/Lexer.cpp
    mips/Parser.cpp
    mips/Bytecode.cpp
    mips/Compiler.cpp
    mips/MipsScriptLoader.cpp scripting/CScript.cpp
    mips/PS1Export.cpp
    project/Project.cpp
    core/Log.cpp
    core/RuntimePaths.cpp
    ui/Mui.cpp
)

add_executable(MipsyncCLI cli/main.cpp ${MIPSYNC_COMMAND_SOURCES})
set_target_properties(MipsyncCLI PROPERTIES OUTPUT_NAME mipsync)

# Keep source-built programs usable outside the compiler's PATH.
if(MINGW)
    get_filename_component(_MIPSYNC_COMPILER_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    foreach(_MIPSYNC_DLL libstdc++-6.dll libwinpthread-1.dll
            libgcc_s_seh-1.dll libgcc_s_dw2-1.dll libgcc_s_sjlj-1.dll)
        if(EXISTS "${_MIPSYNC_COMPILER_DIR}/${_MIPSYNC_DLL}")
            foreach(_MIPSYNC_TARGET MipsyncEngine MipsyncCLI)
                add_custom_command(TARGET ${_MIPSYNC_TARGET} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${_MIPSYNC_COMPILER_DIR}/${_MIPSYNC_DLL}"
                        "$<TARGET_FILE_DIR:${_MIPSYNC_TARGET}>/${_MIPSYNC_DLL}")
            endforeach()
        endif()
    endforeach()
endif()
target_compile_features(MipsyncCLI PRIVATE cxx_std_20)
target_include_directories(MipsyncCLI PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_BINARY_DIR}/generated
)
target_link_libraries(MipsyncCLI PRIVATE
    MipsyncAssetFiles
    nlohmann_json::nlohmann_json
    spdlog::spdlog
    glm::glm
)
if(WIN32)
    target_link_libraries(MipsyncCLI PRIVATE shell32)
endif()
option(MIPSYNC_DEPLOY_LATEST_INSTALL
       "Copy local builds into the newest per-user Mipsync install" ON)
if(WIN32 AND MIPSYNC_DEPLOY_LATEST_INSTALL)
    add_custom_command(TARGET MipsyncCLI POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DCLI_EXE="$<TARGET_FILE:MipsyncCLI>"
            -P "${CMAKE_SOURCE_DIR}/cmake/DeployLatestInstalledCli.cmake"
        COMMENT "Deploying MipsyncCLI to newest installed version"
    )
endif()

add_executable(MipsyncCommandTests
    ${CMAKE_SOURCE_DIR}/tests/CommandPlatformTests.cpp
    ${MIPSYNC_COMMAND_SOURCES}
)
target_compile_features(MipsyncCommandTests PRIVATE cxx_std_20)
target_include_directories(MipsyncCommandTests PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_BINARY_DIR}/generated
)
target_link_libraries(MipsyncCommandTests PRIVATE
    MipsyncAssetFiles
    nlohmann_json::nlohmann_json
    spdlog::spdlog
    glm::glm
)
enable_testing()
add_executable(MipsyncInspectorTests
    ${CMAKE_SOURCE_DIR}/tests/MipsInspectorTests.cpp
    mips/Lexer.cpp mips/Parser.cpp mips/Compiler.cpp mips/Bytecode.cpp mips/PS1Export.cpp)
target_compile_features(MipsyncInspectorTests PRIVATE cxx_std_20)
target_include_directories(MipsyncInspectorTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(MipsyncInspectorTests PRIVATE imgui_lib nlohmann_json::nlohmann_json spdlog::spdlog glm::glm)
add_test(NAME MipsyncInspector COMMAND MipsyncInspectorTests)

add_executable(MipsyncComponentClipboardTests
    ${CMAKE_SOURCE_DIR}/tests/EditorComponentClipboardTests.cpp renderer/Camera.cpp scene/Transform.cpp)
target_compile_features(MipsyncComponentClipboardTests PRIVATE cxx_std_20)
target_include_directories(MipsyncComponentClipboardTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(MipsyncComponentClipboardTests PRIVATE glm::glm)
add_test(NAME MipsyncComponentClipboard COMMAND MipsyncComponentClipboardTests)
add_executable(MipsyncPlayerPackageTests
    ${CMAKE_SOURCE_DIR}/tests/PlayerPackageTests.cpp
    ${MIPSYNC_COMMAND_SOURCES}
    build/PlayerBuild.cpp build/BuildManifest.cpp audio/AudioDecoder.cpp
    audio/MemoryAudioVoice.cpp assets/Material.cpp)
target_compile_features(MipsyncPlayerPackageTests PRIVATE cxx_std_20)
target_include_directories(MipsyncPlayerPackageTests PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(MipsyncPlayerPackageTests PRIVATE MipsyncAssetFiles nlohmann_json::nlohmann_json spdlog::spdlog glm::glm)
if(WIN32)
    target_link_libraries(MipsyncPlayerPackageTests PRIVATE shell32 ole32 shlwapi mfplat mfreadwrite mfuuid winmm)
elseif(APPLE)
    target_link_libraries(MipsyncPlayerPackageTests PRIVATE "-framework AudioToolbox" "-framework CoreFoundation")
endif()
add_test(NAME MipsyncPlayerPackage COMMAND MipsyncPlayerPackageTests $<TARGET_FILE:MipsyncEngine>)
add_test(NAME MipsyncCommandPlatform COMMAND MipsyncCommandTests)
add_executable(MipsyncCScriptTests
    ${CMAKE_SOURCE_DIR}/tests/CScriptTests.cpp scripting/CScript.cpp core/RuntimePaths.cpp mips/Bytecode.cpp)
target_compile_features(MipsyncCScriptTests PRIVATE cxx_std_20)
target_include_directories(MipsyncCScriptTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(MipsyncCScriptTests PRIVATE nlohmann_json::nlohmann_json glm::glm)
add_test(NAME MipsyncCScript COMMAND MipsyncCScriptTests)
set_tests_properties(MipsyncCScript PROPERTIES ENVIRONMENT
    "MIPSYNC_SOURCE_DIR=${CMAKE_SOURCE_DIR};MIPSYNC_PS1_SDK=${CMAKE_SOURCE_DIR}/third_party/.cache/psn00bsdk-macos/sdk")
add_executable(MipsyncProjectRendererTests
    ${CMAKE_SOURCE_DIR}/tests/ProjectRendererTests.cpp renderer/ProjectRenderer.cpp)
target_include_directories(MipsyncProjectRendererTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(MipsyncProjectRendererTests PRIVATE MipsyncAssetFiles)
add_test(NAME MipsyncProjectRenderer COMMAND MipsyncProjectRendererTests)
add_test(NAME MipsyncInstalledVersion COMMAND ${CMAKE_COMMAND}
    "-DWORK_DIR=${CMAKE_BINARY_DIR}/Testing/installed-version"
    "-DDEPLOY_SCRIPT=${CMAKE_SOURCE_DIR}/cmake/DeployLatestInstalledEditor.cmake"
    -P "${CMAKE_SOURCE_DIR}/tests/DeployInstalledVersion.cmake")
add_test(NAME MipsyncAgentSkillAssets COMMAND ${CMAKE_COMMAND}
    "-DWORK_DIR=${CMAKE_BINARY_DIR}/Testing/agent-skill-assets"
    "-DSYNC_SCRIPT=${CMAKE_SOURCE_DIR}/cmake/SyncAgentSkills.cmake"
    -P "${CMAKE_SOURCE_DIR}/tests/AgentSkillAssets.cmake")
add_executable(MipsyncPs1LightingTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1LightingTests.cpp
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/lighting.c)
target_include_directories(MipsyncPs1LightingTests PRIVATE
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime)
add_test(NAME MipsyncPs1Lighting COMMAND MipsyncPs1LightingTests)
add_executable(MipsyncUnlitRendererTests
    ${CMAKE_SOURCE_DIR}/tests/UnlitRendererTests.cpp
    renderer/ProjectRenderer.cpp renderer/Renderer.cpp renderer/Shader.cpp renderer/Mesh.cpp
    renderer/Camera.cpp renderer/Texture.cpp renderer/Framebuffer.cpp
    animation/SkinnedMesh.cpp scene/Transform.cpp core/Log.cpp)
target_include_directories(MipsyncUnlitRendererTests PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(MipsyncUnlitRendererTests PRIVATE GLFW_INCLUDE_NONE)
target_link_libraries(MipsyncUnlitRendererTests PRIVATE
    glad glfw glm::glm spdlog::spdlog stb ufbx tinyobjloader
    MipsyncAssetFiles nlohmann_json::nlohmann_json)
add_test(NAME MipsyncUnlitRenderer COMMAND MipsyncUnlitRendererTests)
add_executable(MipsyncPs1ColorGradingTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1ColorGradingTests.cpp
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/color_grading.c)
target_compile_features(MipsyncPs1ColorGradingTests PRIVATE cxx_std_20)
target_include_directories(MipsyncPs1ColorGradingTests PRIVATE
    ${CMAKE_SOURCE_DIR}/tests/stubs/ps1_gpu
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(MipsyncPs1ColorGradingTests PRIVATE glm::glm)
add_test(NAME MipsyncPs1ColorGrading COMMAND MipsyncPs1ColorGradingTests)
add_executable(MipsyncPs1GpuTransferTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1GpuTransferTests.cpp
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/gpu_transfer.c)
target_include_directories(MipsyncPs1GpuTransferTests PRIVATE
    ${CMAKE_SOURCE_DIR}/tests/stubs/ps1_gpu
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime)
add_test(NAME MipsyncPs1GpuTransfer COMMAND MipsyncPs1GpuTransferTests)
add_executable(MipsyncPs1AnimationPhaseTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1AnimationPhaseTests.cpp
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/scene.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/fixedp.c)
target_include_directories(MipsyncPs1AnimationPhaseTests PRIVATE
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime)
add_test(NAME MipsyncPs1AnimationPhase COMMAND MipsyncPs1AnimationPhaseTests)
add_executable(MipsyncPs1DestroyTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1DestroyTests.cpp
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/scene.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/physics.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/fixedp.c)
target_include_directories(MipsyncPs1DestroyTests PRIVATE
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime)
add_test(NAME MipsyncPs1Destroy COMMAND MipsyncPs1DestroyTests)
add_executable(MipsyncPs1ObjectApiTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1ObjectApiTests.cpp
    mips/Lexer.cpp mips/Parser.cpp mips/Compiler.cpp mips/Bytecode.cpp mips/PS1Export.cpp
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/vm.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/host.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/strings.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/audio_catalog.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/save.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/application.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/scene.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/physics.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/fixedp.c)
target_compile_features(MipsyncPs1ObjectApiTests PRIVATE cxx_std_20)
target_include_directories(MipsyncPs1ObjectApiTests PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/tests/stubs/ps1_host
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime)
target_link_libraries(MipsyncPs1ObjectApiTests PRIVATE nlohmann_json::nlohmann_json spdlog::spdlog glm::glm)
add_test(NAME MipsyncPs1ObjectApi COMMAND MipsyncPs1ObjectApiTests ${CMAKE_SOURCE_DIR}/tests/mips/ObjectReferences.mips)
add_executable(MipsyncPs1SaveTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1SaveTests.cpp
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/save.c)
target_include_directories(MipsyncPs1SaveTests PRIVATE ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime)
add_test(NAME MipsyncPs1Save COMMAND MipsyncPs1SaveTests)
add_executable(MipsyncPs1AotEmitter
    ${CMAKE_SOURCE_DIR}/tests/Ps1AotEmitter.cpp
    mips/Lexer.cpp mips/Parser.cpp mips/Compiler.cpp mips/Bytecode.cpp mips/PS1Export.cpp)
target_include_directories(MipsyncPs1AotEmitter PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(MipsyncPs1AotEmitter PRIVATE nlohmann_json::nlohmann_json spdlog::spdlog glm::glm)
set(MIPSYNC_AOT_TEST_C "${CMAKE_CURRENT_BINARY_DIR}/aot-tests/scripts_data.c")
add_custom_command(OUTPUT "${MIPSYNC_AOT_TEST_C}"
    COMMAND $<TARGET_FILE:MipsyncPs1AotEmitter> "${MIPSYNC_AOT_TEST_C}" "${CMAKE_SOURCE_DIR}/tests/mips"
    DEPENDS MipsyncPs1AotEmitter
        ${CMAKE_SOURCE_DIR}/tests/mips/ObjectReferences.mips
        ${CMAKE_SOURCE_DIR}/tests/mips/ArraysCoroutines.mips
        ${CMAKE_SOURCE_DIR}/tests/mips/NativeParity.mips
    VERBATIM)
add_executable(MipsyncPs1NativeTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1ObjectApiTests.cpp "${MIPSYNC_AOT_TEST_C}"
    mips/Lexer.cpp mips/Parser.cpp mips/Compiler.cpp mips/Bytecode.cpp mips/PS1Export.cpp
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/native.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/host.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/strings.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/audio_catalog.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/save.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/application.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/scene.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/physics.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/fixedp.c)
target_compile_definitions(MipsyncPs1NativeTests PRIVATE MIPSYNC_SCRIPT_AOT=1)
target_include_directories(MipsyncPs1NativeTests PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/tests/stubs/ps1_host ${CMAKE_SOURCE_DIR}/resources/scripting/include
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime)
target_link_libraries(MipsyncPs1NativeTests PRIVATE nlohmann_json::nlohmann_json spdlog::spdlog glm::glm)
add_test(NAME MipsyncPs1Native COMMAND MipsyncPs1NativeTests ${CMAKE_SOURCE_DIR}/tests/mips/ObjectReferences.mips)
add_executable(MipsyncPs1ViewmodelProjectionTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1ViewmodelProjectionTests.c)
add_test(NAME MipsyncPs1ViewmodelProjection COMMAND MipsyncPs1ViewmodelProjectionTests)
add_executable(MipsyncPs1ClipMathTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1ClipMathTests.c)
add_test(NAME MipsyncPs1ClipMath COMMAND MipsyncPs1ClipMathTests)
add_executable(MipsyncPs1GpuClippingTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1GpuClippingTests.c)
add_test(NAME MipsyncPs1GpuClipping COMMAND MipsyncPs1GpuClippingTests)
add_executable(MipsyncPs1PacketFragmentTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1PacketFragmentTests.c)
add_test(NAME MipsyncPs1PacketFragment COMMAND MipsyncPs1PacketFragmentTests)
add_executable(MipsyncPs1FogBoundsTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1FogBoundsTests.c)
add_test(NAME MipsyncPs1FogBounds COMMAND MipsyncPs1FogBoundsTests)
add_executable(MipsyncPs1WorldProjectionTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1WorldProjectionTests.c)
add_test(NAME MipsyncPs1WorldProjection COMMAND MipsyncPs1WorldProjectionTests)
add_executable(MipsyncPs1GteRotationTests ${CMAKE_SOURCE_DIR}/tests/Ps1GteRotationTests.c)
add_test(NAME MipsyncPs1GteRotation COMMAND MipsyncPs1GteRotationTests)
add_executable(MipsyncPs1AffineSubdivisionTests ${CMAKE_SOURCE_DIR}/tests/Ps1AffineSubdivisionTests.c)
add_test(NAME MipsyncPs1AffineSubdivision COMMAND MipsyncPs1AffineSubdivisionTests)
add_executable(MipsyncPs1TexturePaletteTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1TexturePaletteTests.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/textures.c)
target_include_directories(MipsyncPs1TexturePaletteTests PRIVATE
    ${CMAKE_SOURCE_DIR}/tests/stubs/ps1_textures)
add_test(NAME MipsyncPs1TexturePalette COMMAND MipsyncPs1TexturePaletteTests)
add_executable(MipsyncPs1TextureUnpackTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1TextureUnpackTests.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/textures.c)
target_include_directories(MipsyncPs1TextureUnpackTests PRIVATE
    ${CMAKE_SOURCE_DIR}/tests/stubs/ps1_textures)
add_test(NAME MipsyncPs1TextureUnpack COMMAND MipsyncPs1TextureUnpackTests)
add_executable(MipsyncPs1TextureResolutionTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1TextureResolutionTests.cpp
    mips/PS1TextureExport.cpp assets/Material.cpp assets/BuiltinAssets.cpp
    core/RuntimePaths.cpp core/Log.cpp)
target_include_directories(MipsyncPs1TextureResolutionTests PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(MipsyncPs1TextureResolutionTests PRIVATE
    glm::glm spdlog::spdlog stb MipsyncAssetFiles nlohmann_json::nlohmann_json)
add_test(NAME MipsyncPs1TextureResolution COMMAND MipsyncPs1TextureResolutionTests)
add_executable(MipsyncPs1BootBrandGenerator
    ${CMAKE_SOURCE_DIR}/tools/generate-ps1-boot-brand.cpp)
target_include_directories(MipsyncPs1BootBrandGenerator PRIVATE ${imgui_SOURCE_DIR})
target_link_libraries(MipsyncPs1BootBrandGenerator PRIVATE stb)
set(MIPSYNC_BOOT_BRAND_IMAGE "${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/boot_brand_image.h")
add_custom_command(OUTPUT "${MIPSYNC_BOOT_BRAND_IMAGE}"
    COMMAND MipsyncPs1BootBrandGenerator
        "${CMAKE_SOURCE_DIR}/resources/icons/app_icon.png"
        "${CMAKE_SOURCE_DIR}/resources/fonts/Inter-SemiBold.ttf"
        "-"
        "-" "${MIPSYNC_BOOT_BRAND_IMAGE}"
    DEPENDS MipsyncPs1BootBrandGenerator
        "${CMAKE_SOURCE_DIR}/resources/icons/app_icon.png"
        "${CMAKE_SOURCE_DIR}/resources/fonts/Inter-SemiBold.ttf"
    VERBATIM)
add_custom_target(MipsyncPs1BootBrandAssets DEPENDS "${MIPSYNC_BOOT_BRAND_IMAGE}")
add_dependencies(MipsyncEngine MipsyncPs1BootBrandAssets)
add_executable(MipsyncPs1BootLogoTests ${CMAKE_SOURCE_DIR}/tests/Ps1BootLogoTests.cpp ps1/BootLogo.cpp)
target_include_directories(MipsyncPs1BootLogoTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(MipsyncPs1BootLogoTests PRIVATE
    MIPSYNC_BOOT_LICENSE="${CMAKE_SOURCE_DIR}/templates/ps1/licensej.dat")
add_test(NAME MipsyncPs1BootLogo COMMAND MipsyncPs1BootLogoTests)
add_executable(MipsyncPs1BootBrandTests ${CMAKE_SOURCE_DIR}/tests/Ps1BootBrandTests.c)
target_include_directories(MipsyncPs1BootBrandTests PRIVATE ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime)
add_dependencies(MipsyncPs1BootBrandTests MipsyncPs1BootBrandAssets)
add_test(NAME MipsyncPs1BootBrand COMMAND MipsyncPs1BootBrandTests)
find_path(MIPSYNC_TEST_PAD_SDK psxpad.h
    HINTS "${CMAKE_SOURCE_DIR}/third_party/.cache/psn00bsdk-build/sdk/PSn00bSDK-0.24-win32/include/libpsn00b")
if(MIPSYNC_TEST_PAD_SDK)
    add_executable(MipsyncPs1PadBackendTests ${CMAKE_SOURCE_DIR}/tests/Ps1PadBackendTests.c
        ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/fixedp.c)
    target_include_directories(MipsyncPs1PadBackendTests PRIVATE
        ${CMAKE_SOURCE_DIR}/tests/stubs/ps1_input
        ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime)
    target_compile_definitions(MipsyncPs1PadBackendTests PRIVATE
        MIPSYNC_TEST_PAD_HEADER="${MIPSYNC_TEST_PAD_SDK}/psxpad.h")
    add_test(NAME MipsyncPs1PadBackend COMMAND MipsyncPs1PadBackendTests)
endif()
add_executable(MipsyncMuiTests ${CMAKE_SOURCE_DIR}/tests/MuiTests.cpp ui/Mui.cpp)
target_include_directories(MipsyncMuiTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(MipsyncMuiTests PRIVATE glm::glm nlohmann_json::nlohmann_json)
add_test(NAME MipsyncMui COMMAND MipsyncMuiTests)
add_executable(MipsyncMidiTests
    ${CMAKE_SOURCE_DIR}/tests/MidiTests.cpp audio/MidiFile.cpp)
target_link_libraries(MipsyncMidiTests PRIVATE MipsyncAssetFiles)
target_include_directories(MipsyncMidiTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_features(MipsyncMidiTests PRIVATE cxx_std_20)
add_test(NAME MipsyncMidi COMMAND MipsyncMidiTests)

add_executable(MipsyncPs1FrameTimingTests ${CMAKE_SOURCE_DIR}/tests/Ps1FrameTimingTests.cpp
    ${CMAKE_SOURCE_DIR}/tests/Ps1FrameTimingTests.c
    ${CMAKE_SOURCE_DIR}/templates/ps1/starter/runtime/fixedp.c)
target_compile_features(MipsyncPs1FrameTimingTests PRIVATE cxx_std_20)
add_test(NAME MipsyncPs1FrameTiming COMMAND MipsyncPs1FrameTimingTests)
add_executable(MipsyncInputTests ${CMAKE_SOURCE_DIR}/tests/InputTests.cpp)
target_compile_features(MipsyncInputTests PRIVATE cxx_std_20)
target_include_directories(MipsyncInputTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(MipsyncInputTests PRIVATE glm::glm glfw)
add_test(NAME MipsyncInput COMMAND MipsyncInputTests)
add_test(NAME MipsyncMipsVM COMMAND MipsyncEngine --test-mips-runtime
    "${CMAKE_SOURCE_DIR}/tests/mips/ArraysCoroutines.mips")
add_executable(MipsyncComponentPickerTests
    ${CMAKE_SOURCE_DIR}/tests/EditorComponentPickerTests.cpp editor/EditorComponentPicker.cpp editor/EditorMenu.cpp
    editor/EditorTheme.cpp editor/EditorIconSet.cpp
    "${CMAKE_BINARY_DIR}/generated/EditorIconSvgs.h" "${CMAKE_BINARY_DIR}/generated/EditorAssetIconSvgs.h"
    "${CMAKE_BINARY_DIR}/generated/EditorComponentIconSvgs.h")
target_compile_features(MipsyncComponentPickerTests PRIVATE cxx_std_20)
target_include_directories(MipsyncComponentPickerTests PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/extern/glad/include
    ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(MipsyncComponentPickerTests PRIVATE imgui_lib glad nanosvg nlohmann_json::nlohmann_json glm::glm)
if(WIN32)
    target_link_libraries(MipsyncComponentPickerTests PRIVATE user32 gdi32)
endif()
add_test(NAME MipsyncComponentPicker COMMAND MipsyncComponentPickerTests)
add_executable(MipsyncPs1EmulatorArgsTests
    ${CMAKE_SOURCE_DIR}/tests/Ps1EmulatorArgsTests.cpp ps1/Ps1EmulatorArgs.cpp)
target_compile_features(MipsyncPs1EmulatorArgsTests PRIVATE cxx_std_20)
target_include_directories(MipsyncPs1EmulatorArgsTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME MipsyncPs1EmulatorArgs COMMAND MipsyncPs1EmulatorArgsTests)
add_executable(MipsyncPreferencesTests
    ${CMAKE_SOURCE_DIR}/tests/EditorPreferencesTests.cpp
    editor/EditorPreferences.cpp editor/EditorDropdown.cpp editor/EditorMenu.cpp
    editor/EditorSlider.cpp editor/EditorTheme.cpp editor/EditorIconSet.cpp
    "${CMAKE_BINARY_DIR}/generated/EditorIconSvgs.h" "${CMAKE_BINARY_DIR}/generated/EditorAssetIconSvgs.h"
    "${CMAKE_BINARY_DIR}/generated/EditorComponentIconSvgs.h")
target_compile_features(MipsyncPreferencesTests PRIVATE cxx_std_20)
target_include_directories(MipsyncPreferencesTests PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/extern/glad/include
    ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(MipsyncPreferencesTests PRIVATE imgui_lib glad nanosvg nlohmann_json::nlohmann_json glm::glm)
if(WIN32)
    target_link_libraries(MipsyncPreferencesTests PRIVATE user32 gdi32)
endif()
add_test(NAME MipsyncPreferences COMMAND MipsyncPreferencesTests)
add_executable(MipsyncMeshPartsTests ${CMAKE_SOURCE_DIR}/tests/MeshPartsTests.cpp
    renderer/Mesh.cpp core/Log.cpp)
target_compile_features(MipsyncMeshPartsTests PRIVATE cxx_std_20)
target_include_directories(MipsyncMeshPartsTests PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(MipsyncMeshPartsTests PRIVATE
    glad glm::glm spdlog::spdlog ufbx tinyobjloader MipsyncAssetFiles nlohmann_json::nlohmann_json)
add_test(NAME MipsyncMeshParts COMMAND MipsyncMeshPartsTests)
if(WIN32)
    add_executable(MipsyncPreferencesNativeTests
        ${CMAKE_SOURCE_DIR}/tests/EditorPreferencesNativeTests.cpp
        editor/EditorPreferences.cpp editor/EditorDropdown.cpp editor/EditorMenu.cpp
        editor/EditorSlider.cpp editor/EditorTheme.cpp editor/EditorIconSet.cpp
        "${CMAKE_BINARY_DIR}/generated/EditorIconSvgs.h" "${CMAKE_BINARY_DIR}/generated/EditorAssetIconSvgs.h"
    "${CMAKE_BINARY_DIR}/generated/EditorComponentIconSvgs.h")
    target_compile_features(MipsyncPreferencesNativeTests PRIVATE cxx_std_20)
    target_include_directories(MipsyncPreferencesNativeTests PRIVATE
        ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/extern/glad/include ${CMAKE_BINARY_DIR}/generated)
    target_link_libraries(MipsyncPreferencesNativeTests PRIVATE
        imgui_lib glad nanosvg nlohmann_json::nlohmann_json glm::glm user32 gdi32)
    add_test(NAME MipsyncPreferencesNative COMMAND MipsyncPreferencesNativeTests)
    set_tests_properties(MipsyncPreferencesNative PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
add_test(NAME MipsyncRuntimeRegression
    COMMAND $<TARGET_FILE:MipsyncEngine>
            --test-mips-runtime "${CMAKE_SOURCE_DIR}/tests/mips/ArraysCoroutines.mips")
# Both entries execute the same round-trip tests with shared legacy temp paths.
set_tests_properties(MipsyncMipsVM MipsyncRuntimeRegression PROPERTIES
    RESOURCE_LOCK MipsyncRuntimeFixtures)
add_test(NAME MipsyncSilentHillControllerValidation
    COMMAND $<TARGET_FILE:MipsyncEngine>
            --validate-mips "${CMAKE_SOURCE_DIR}/tests/mips/SilentHillController.mips")
add_test(NAME MipsyncProModelerBevel
    COMMAND $<TARGET_FILE:MipsyncEngine> --test-promodeler-bevel)
add_test(NAME MipsyncMeshCollider
    COMMAND $<TARGET_FILE:MipsyncEngine> --test-mesh-collider)

if(WIN32)
    find_program(MIPSYNC_TEST_POWERSHELL NAMES pwsh powershell REQUIRED)
    add_test(NAME MipsyncPs1ModelPartsAndSubdivision
        COMMAND "${MIPSYNC_TEST_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_SOURCE_DIR}/tests/Ps1ModelPartsAndSubdivision.ps1"
            -EngineExe $<TARGET_FILE:MipsyncEngine>
            -WorkDir "${CMAKE_BINARY_DIR}/tests/ps1-model-parts-and-subdivision")
    add_test(NAME MipsyncUnicodeCommandLine
        COMMAND "${MIPSYNC_TEST_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_SOURCE_DIR}/tests/UnicodeCommandLine.ps1"
            -EngineExe $<TARGET_FILE:MipsyncEngine>
            -WorkDir "${CMAKE_BINARY_DIR}/Testing/unicode-command-line")
    add_test(NAME MipsyncPs1SampleExport
        COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_SOURCE_DIR}/tests/Ps1SampleExport.ps1"
            -EngineExe "$<TARGET_FILE:MipsyncEngine>"
            -WorkDir "${CMAKE_BINARY_DIR}/Testing/ps1-sample-export")
    add_test(NAME MipsyncPs1MidiExport
        COMMAND "${MIPSYNC_TEST_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_SOURCE_DIR}/tests/Ps1MidiExport.ps1"
            -EngineExe $<TARGET_FILE:MipsyncEngine>
            -WorkDir "${CMAKE_BINARY_DIR}/Testing/ps1-midi-export")
    add_test(NAME MipsyncPs1StartupSceneOrder
        COMMAND "${MIPSYNC_TEST_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_SOURCE_DIR}/tests/Ps1StartupScene.ps1"
            -EngineExe $<TARGET_FILE:MipsyncEngine>
            -WorkDir "${CMAKE_BINARY_DIR}/Testing/ps1-startup-scene")
    add_test(NAME MipsyncPs1VisualExport
        COMMAND "${MIPSYNC_TEST_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_SOURCE_DIR}/tests/Ps1VisualExport.ps1"
            -EngineExe $<TARGET_FILE:MipsyncEngine>
            -WorkDir "${CMAKE_BINARY_DIR}/Testing/ps1-visual-export")
endif()

# Target properties
target_compile_features(MipsyncEngine PRIVATE cxx_std_20)
set_target_properties(MipsyncEngine PROPERTIES 
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

configure_file(
    "${CMAKE_SOURCE_DIR}/cmake/EngineVersion.h.in"
    "${CMAKE_BINARY_DIR}/generated/EngineVersion.h"
    @ONLY)

# Include directories
target_include_directories(MipsyncEngine PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/extern/glad/include
    ${CMAKE_BINARY_DIR}/generated
)

# Link libraries
target_link_libraries(MipsyncEngine PRIVATE
    MipsyncSkinnedSurfaceReduction
    glad
    glfw
    glm::glm
    spdlog::spdlog
    MipsyncAssetFiles
    nlohmann_json::nlohmann_json
    imgui_lib
    imguizmo_lib
    nanosvg
    stb
    tinyobjloader
    ufbx
    Jolt
)

target_compile_definitions(MipsyncEngine PRIVATE GLFW_INCLUDE_NONE)

if(APPLE)
    target_link_libraries(MipsyncEngine PRIVATE 
        "-framework Cocoa" "-framework CoreText" "-framework AudioToolbox")
endif()

# Windows specific
if(WIN32)
    target_link_libraries(MipsyncEngine PRIVATE comdlg32 ole32 oleaut32 shlwapi uuid winmm mfplat mfreadwrite mfuuid)
    if(EXISTS "${CMAKE_SOURCE_DIR}/resources/icons/app_icon.ico")
        enable_language(RC)
        target_sources(MipsyncEngine PRIVATE "${CMAKE_SOURCE_DIR}/resources/MipsyncEngine.rc")
    endif()
endif()
if(WIN32 AND NOT MSVC)
    # MinGW standard libs
    target_link_libraries(MipsyncEngine PRIVATE opengl32 gdi32 user32 shell32)
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/resources/icons/app_icon.png")
    add_custom_command(TARGET MipsyncEngine POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:MipsyncEngine>/resources/icons"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/resources/icons/app_icon.png"
            "$<TARGET_FILE_DIR:MipsyncEngine>/resources/icons/app_icon.png"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/resources/icons/dock_icon.png"
            "$<TARGET_FILE_DIR:MipsyncEngine>/resources/icons/dock_icon.png"
        COMMENT "Copying window icon next to executable"
    )
endif()

# C scripting: the API headers (<mipsync.h>) and the bundled Zig toolchain,
# whose clang reads scripts for the Inspector and compiles them for Play.
add_custom_command(TARGET MipsyncEngine POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/resources/scripting"
        "$<TARGET_FILE_DIR:MipsyncEngine>/resources/scripting"
    COMMENT "Copying the C scripting headers next to executable"
)
set(MIPSYNC_ZIG_CACHE "${CMAKE_SOURCE_DIR}/third_party/.cache/zig" CACHE PATH
    "Zig toolchain bundled for C scripts (scripts/fetch_zig.sh)")
if(EXISTS "${MIPSYNC_ZIG_CACHE}/LICENSE")
    set(_zig_stamp "${CMAKE_CURRENT_BINARY_DIR}/zig.stamp")
    set(_zig_dst "$<TARGET_FILE_DIR:MipsyncEngine>/toolchain/zig")
    add_custom_command(
        OUTPUT "${_zig_stamp}"
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${_zig_dst}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${MIPSYNC_ZIG_CACHE}" "${_zig_dst}"
        COMMAND ${CMAKE_COMMAND} -E touch "${_zig_stamp}"
        DEPENDS "${MIPSYNC_ZIG_CACHE}/LICENSE"
        COMMENT "Bundling the Zig toolchain for C scripts"
        VERBATIM)
    add_custom_target(MipsyncZig DEPENDS "${_zig_stamp}")
    add_dependencies(MipsyncEngine MipsyncZig)
else()
    message(STATUS "Zig not found in ${MIPSYNC_ZIG_CACHE}: run scripts/fetch_zig.sh to enable C scripts.")
endif()

# Read-only built-in assets (default material + checker texture) referenced
# by projects as "builtin/...". They are engine files, never project files.
if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/resources/builtin")
    add_custom_command(TARGET MipsyncEngine POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_SOURCE_DIR}/resources/builtin"
            "$<TARGET_FILE_DIR:MipsyncEngine>/resources/builtin"
        COMMENT "Copying built-in resources next to executable"
    )
endif()

if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/resources/fonts")
    add_custom_command(TARGET MipsyncEngine POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_SOURCE_DIR}/resources/fonts"
            "$<TARGET_FILE_DIR:MipsyncEngine>/resources/fonts"
        COMMENT "Copying UI fonts next to executable"
    )
endif()

# License notices for source adapted from third-party UI systems must ship
# beside binary distributions as well as remain in the source files.
if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/resources/licenses")
    add_custom_command(TARGET MipsyncEngine POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_SOURCE_DIR}/resources/licenses"
            "$<TARGET_FILE_DIR:MipsyncEngine>/resources/licenses"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/third_party/licenses/NANOSVG.txt"
            "$<TARGET_FILE_DIR:MipsyncEngine>/resources/licenses/NANOSVG.txt"
        COMMENT "Copying third-party license notices next to executable"
    )
endif()

if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/resources/icons/project")
    add_custom_command(TARGET MipsyncEngine POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_SOURCE_DIR}/resources/icons/project"
            "$<TARGET_FILE_DIR:MipsyncEngine>/resources/icons/project"
        COMMENT "Copying project panel icons next to executable"
    )
endif()

if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/tools/vscode-mips")
    add_custom_command(TARGET MipsyncEngine POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DSRC_DIR="${CMAKE_SOURCE_DIR}"
            -DDST_DIR="$<TARGET_FILE_DIR:MipsyncEngine>"
            -P "${CMAKE_SOURCE_DIR}/cmake/CopyMipsIdeTools.cmake"
        COMMENT "Copying Mips# IDE integration tools next to executable"
    )
endif()

# Ship reusable Agent Skills next to the editor so coding agents can install
# the version that matches the bundled CLI protocol and command surface.
if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/skills")
    # A documentation-only update must propagate even when neither executable
    # needs relinking. CLI-only builds also need their matching bundled Skill.
    add_custom_target(MipsyncAgentSkillAssets
        COMMAND ${CMAKE_COMMAND}
            "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}/skills"
            "-DDESTINATION_DIR=$<TARGET_FILE_DIR:MipsyncCLI>/skills"
            -P "${CMAKE_SOURCE_DIR}/cmake/SyncAgentSkills.cmake"
        COMMENT "Synchronizing bundled Mipsync Agent Skills")
    add_dependencies(MipsyncEngine MipsyncAgentSkillAssets)
    add_dependencies(MipsyncCLI MipsyncAgentSkillAssets)
    if(WIN32 AND MIPSYNC_DEPLOY_LATEST_INSTALL)
        add_custom_command(TARGET MipsyncAgentSkillAssets POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                "-DBUILD_DIR=$<TARGET_FILE_DIR:MipsyncCLI>"
                -DSKILLS_ONLY=ON
                -P "${CMAKE_SOURCE_DIR}/cmake/DeployLatestInstalledEditor.cmake")
    endif()
endif()

# Copy Hub artifacts next to the engine so double-clicking the engine
# launches the newest locally-built Hub (and updater) without manual copying.
add_custom_command(TARGET MipsyncEngine POST_BUILD
    COMMAND ${CMAKE_COMMAND}
        -DSRC_DIR="${CMAKE_SOURCE_DIR}"
        -DDST_DIR="$<TARGET_FILE_DIR:MipsyncEngine>"
        -P "${CMAKE_SOURCE_DIR}/cmake/CopyHubArtifacts.cmake"
    COMMENT "Copying Hub artifacts next to engine (if present)"
)

if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/templates/ps1")
    get_property(_MIPSYNC_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    set(_MIPSYNC_TEMPLATE_STAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    if(_MIPSYNC_MULTI_CONFIG)
        string(APPEND _MIPSYNC_TEMPLATE_STAGE_DIR "/$<CONFIG>")
    endif()
    set(_MIPSYNC_TEMPLATE_COPY_COMMAND copy_directory)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.26)
        set(_MIPSYNC_TEMPLATE_COPY_COMMAND copy_directory_if_different)
    endif()
    add_custom_target(MipsyncPs1TemplateAssets
        COMMAND ${CMAKE_COMMAND} -E ${_MIPSYNC_TEMPLATE_COPY_COMMAND}
            "${CMAKE_SOURCE_DIR}/templates/ps1"
            "${_MIPSYNC_TEMPLATE_STAGE_DIR}/templates/ps1"
        COMMENT "Synchronizing PS1 build templates"
    )
    add_dependencies(MipsyncPs1TemplateAssets MipsyncPs1BootBrandAssets)
    add_dependencies(MipsyncEngine MipsyncPs1TemplateAssets)
    if(WIN32 AND MIPSYNC_DEPLOY_LATEST_INSTALL)
        add_custom_command(TARGET MipsyncPs1TemplateAssets POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                -DBUILD_DIR=${_MIPSYNC_TEMPLATE_STAGE_DIR}
                -DPS1_TEMPLATES_ONLY=ON
                -P "${CMAKE_SOURCE_DIR}/cmake/DeployLatestInstalledEditor.cmake")
    endif()
endif()

# Keep each platform's runtime separate. The upstream macOS bundle includes
# its own libraries and OpenBIOS, so copy the complete signed app.
if(APPLE AND (CMAKE_OSX_ARCHITECTURES STREQUAL "arm64" OR
              (NOT CMAKE_OSX_ARCHITECTURES AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64")))
    option(MIPSYNC_BUNDLE_PS1_RUNTIME "Bundle the Apple Silicon PCSX-Redux runtime" ON)
    # A runtime packaged from the Mipsync PCSX-Redux fork
    # (tools/mipsync/package-macos.sh there) runs inside the editor's
    # Emulator panel. Without one, the official release is fetched and runs
    # in its own window.
    set(MIPSYNC_PS1_EMULATOR_PACKAGE "" CACHE PATH
        "Packaged Mipsync PCSX-Redux runtime (emulator/, bios/); empty: fetch the official release")
    if(MIPSYNC_BUNDLE_PS1_RUNTIME AND MIPSYNC_PS1_EMULATOR_PACKAGE)
        if(NOT EXISTS "${MIPSYNC_PS1_EMULATOR_PACKAGE}/BUILD.txt")
            message(FATAL_ERROR "MIPSYNC_PS1_EMULATOR_PACKAGE has no BUILD.txt: ${MIPSYNC_PS1_EMULATOR_PACKAGE}")
        endif()
        set(_runtime "${MIPSYNC_PS1_EMULATOR_PACKAGE}")
        set_property(TARGET MipsyncEngine APPEND PROPERTY LINK_DEPENDS "${_runtime}/BUILD.txt")
        add_custom_command(TARGET MipsyncEngine POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E rm -rf "$<TARGET_FILE_DIR:MipsyncEngine>/ps1_runtime"
            COMMAND /usr/bin/ditto "${_runtime}" "$<TARGET_FILE_DIR:MipsyncEngine>/ps1_runtime"
            COMMENT "Bundling the Mipsync PCSX-Redux fork and OpenBIOS"
            VERBATIM)
    elseif(MIPSYNC_BUNDLE_PS1_RUNTIME)
        set(_runtime "${CMAKE_BINARY_DIR}/pcsx-redux-macos-arm64")
        set(_fetch "${CMAKE_SOURCE_DIR}/scripts/fetch_ps1_runtime_macos.sh")
        add_custom_command(
            OUTPUT "${_runtime}/BUILD.txt"
            BYPRODUCTS
                "${_runtime}/emulator/PCSX-Redux.app/Contents/MacOS/PCSX-Redux"
                "${_runtime}/bios/openbios.bin"
            COMMAND /bin/bash "${_fetch}" "${_runtime}"
            DEPENDS "${_fetch}"
            COMMENT "Fetching Apple Silicon PCSX-Redux and OpenBIOS"
            VERBATIM)
        add_custom_target(MipsyncMacPs1Runtime DEPENDS "${_runtime}/BUILD.txt")
        add_dependencies(MipsyncEngine MipsyncMacPs1Runtime)
        set_property(TARGET MipsyncEngine APPEND PROPERTY LINK_DEPENDS "${_runtime}/BUILD.txt")
        add_custom_command(TARGET MipsyncEngine POST_BUILD
            COMMAND /usr/bin/ditto "${_runtime}" "$<TARGET_FILE_DIR:MipsyncEngine>/ps1_runtime"
            COMMENT "Bundling the macOS PCSX-Redux app"
            VERBATIM)
    endif()
elseif(WIN32 AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/ps1_runtime/emulator/pcsx-redux.exe")
    set(_MIPSYNC_RUNTIME_COPY_COMMAND copy_directory)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.26)
        set(_MIPSYNC_RUNTIME_COPY_COMMAND copy_directory_if_different)
    endif()
    add_custom_command(TARGET MipsyncEngine POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E ${_MIPSYNC_RUNTIME_COPY_COMMAND}
            "${CMAKE_SOURCE_DIR}/third_party/ps1_runtime"
            "$<TARGET_FILE_DIR:MipsyncEngine>/ps1_runtime"
        COMMENT "Bundling PCSX-Redux PS1 runtime next to executable"
    )
elseif(WIN32)
    message(STATUS "Run scripts/fetch_ps1_runtime.ps1 to bundle PCSX-Redux and OpenBIOS.")
endif()

# Bundle PSn00bSDK (GCC, binutils, libraries, mkpsxiso) as ps1_sdk/ next to
# the editor, so PS1 builds need no separate toolchain install. The SDK is
# built from source once by scripts/build_psn00bsdk_macos.sh (slow: GCC).
if(APPLE)
    option(MIPSYNC_BUNDLE_PS1_SDK "Bundle PSn00bSDK with the editor" ON)
    set(MIPSYNC_PS1_SDK_CACHE "${CMAKE_SOURCE_DIR}/third_party/.cache/psn00bsdk-macos" CACHE PATH
        "Where scripts/build_psn00bsdk_macos.sh builds the bundled PSn00bSDK")
    if(MIPSYNC_BUNDLE_PS1_SDK)
        set(_sdk "${MIPSYNC_PS1_SDK_CACHE}/sdk")
        set(_sdk_script "${CMAKE_SOURCE_DIR}/scripts/build_psn00bsdk_macos.sh")
        set(_sdk_dst "$<TARGET_FILE_DIR:MipsyncEngine>/ps1_sdk")
        add_custom_command(
            OUTPUT "${_sdk}/SOURCES.txt"
            COMMAND /bin/bash "${_sdk_script}" "${MIPSYNC_PS1_SDK_CACHE}"
            COMMENT "Building PSn00bSDK (GCC, binutils) from source"
            VERBATIM)
        set(_sdk_stamp "${CMAKE_CURRENT_BINARY_DIR}/ps1_sdk.stamp")
        add_custom_command(
            OUTPUT "${_sdk_stamp}"
            COMMAND ${CMAKE_COMMAND} -E rm -rf "${_sdk_dst}"
            COMMAND /usr/bin/ditto "${_sdk}" "${_sdk_dst}"
            COMMAND ${CMAKE_COMMAND} -E touch "${_sdk_stamp}"
            DEPENDS "${_sdk}/SOURCES.txt"
            COMMENT "Bundling PSn00bSDK"
            VERBATIM)
        add_custom_target(MipsyncPs1Sdk DEPENDS "${_sdk_stamp}")
        add_dependencies(MipsyncEngine MipsyncPs1Sdk)
    endif()
endif()

# Bundle Ninja next to the editor so Build PS1 works without a separate install.
# The bundled Ninja is a Windows program; other hosts use the one on PATH.
set(_MIPSYNC_NINJA "${CMAKE_SOURCE_DIR}/third_party/.cache/ninja/ninja.exe")
if(NOT EXISTS "${_MIPSYNC_NINJA}")
    set(_MIPSYNC_NINJA "${CMAKE_SOURCE_DIR}/tools/ninja.exe")
endif()
if(WIN32 AND EXISTS "${_MIPSYNC_NINJA}")
    add_custom_command(TARGET MipsyncEngine POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:MipsyncEngine>/tools"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_MIPSYNC_NINJA}"
            "$<TARGET_FILE_DIR:MipsyncEngine>/tools/ninja.exe"
        COMMENT "Copying Ninja next to executable for PS1 builds"
    )
endif()

# Keep the newest per-user installed editor in sync with local builds. The
# deployment script preserves install-only DLLs, Hub files, and user settings.
if(WIN32 AND MIPSYNC_DEPLOY_LATEST_INSTALL)
    add_custom_command(TARGET MipsyncEngine POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DBUILD_DIR="$<TARGET_FILE_DIR:MipsyncEngine>"
            -P "${CMAKE_SOURCE_DIR}/cmake/DeployLatestInstalledEditor.cmake"
        COMMENT "Deploying editor build to newest installed version"
    )
endif()

# PC game player: the engine without the GPL-licensed editor sources, so
# games built with Mipsync ship an MIT-licensed binary (PlayerBuild copies
# it in place of the editor executable). It mirrors MipsyncEngine's build
# settings; MIPSYNC_BUILD_PLAYER=OFF skips it for quicker local builds.
option(MIPSYNC_BUILD_PLAYER "Build the MIT-licensed PC game player" ON)
if(MIPSYNC_BUILD_PLAYER)
    add_executable(MipsyncPlayer ${MIPSYNC_ENGINE_SOURCES})
    foreach(_prop INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS COMPILE_FEATURES
                  LINK_LIBRARIES LINK_OPTIONS)
        get_target_property(_value MipsyncEngine ${_prop})
        if(_value)
            set_property(TARGET MipsyncPlayer APPEND PROPERTY ${_prop} ${_value})
        endif()
    endforeach()
    foreach(_prop CXX_STANDARD CXX_STANDARD_REQUIRED CXX_EXTENSIONS RUNTIME_OUTPUT_DIRECTORY
                  RUNTIME_OUTPUT_DIRECTORY_DEBUG RUNTIME_OUTPUT_DIRECTORY_RELEASE WIN32_EXECUTABLE
                  MSVC_RUNTIME_LIBRARY)
        get_target_property(_value MipsyncEngine ${_prop})
        if(_value)
            set_target_properties(MipsyncPlayer PROPERTIES ${_prop} "${_value}")
        endif()
    endforeach()
    if(WIN32 AND EXISTS "${CMAKE_SOURCE_DIR}/resources/MipsyncEngine.rc")
        target_sources(MipsyncPlayer PRIVATE "${CMAKE_SOURCE_DIR}/resources/MipsyncEngine.rc")
    endif()
    add_dependencies(MipsyncPlayer MipsyncPs1BootBrandAssets)
    # The editor's install copies the player beside itself.
    add_dependencies(MipsyncEngine MipsyncPlayer)
endif()
