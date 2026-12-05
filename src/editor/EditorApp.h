#pragma once
// ─────────────────────────────────────────────────
// Mipsync Engine — Editor Application
// ─────────────────────────────────────────────────

#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include "../renderer/Camera.h"
#include "../renderer/Framebuffer.h"
#include "../renderer/Renderer.h"
#include "EditorSceneCamera.h"
#include "EditorUndoStack.h"
#include "EditorCameraGizmo.h"
#include "GameViewSettings.h"
#include "EditorBuildSettings.h"
#include "EditorComponentPicker.h"
#include "EditorPreferences.h"
#include "EditorPlaySession.h"
#include <imgui.h>
#include <ImGuizmo.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace MipsyncEngine {
class EditorToolbar;
struct EditorPlayPreparation;

namespace Command { class EditorCommandHost; }

class Engine;
class Entity;
class AssetBrowserPanel;
class EditorComponentClipboard;
struct Component;

enum class DockLayoutPreset {
    ClassicEditor,
    SceneTopGameBottom,
};

class EditorApp {
public:
    EditorApp(Engine* engine);
    ~EditorApp();

    void Init();
    void Shutdown();

    void BeginFrame();
    void EndFrame();
    void OnImGuiRender();

    bool IsPlaying() const { return m_IsPlaying; }
    bool IsPreparingPlay() const { return m_PlaySetupStep >= 0; }
    const std::string& GetPlaySetupError() const { return m_PlaySetupError; }
    bool IsPlayPreparationRunning() const;
    bool IsPaused() const { return m_IsPaused; }
    void SetPlayPaused(bool paused);
    const GameViewSettings& GetGameViewSettings() const { return m_GameViewSettings; }
    const EditorPreferences& GetPreferences() const { return m_Preferences; }
    bool ConsumeSingleStepRequest() {
        const bool requested = m_StepOneFrame;
        m_StepOneFrame = false;
        return requested;
    }

    void SetAutoPlayOnStart(bool enabled) { m_AutoPlayOnStart = enabled; }
    void TickAutoPlayOnStart();

    /// Advances one preparation stage, after its loading frame has been presented.
    void TickPendingPlaySetup();
    void PumpPreparationCommands();

    void HandlePlayModeShortcuts();
    void HandleEditorShortcuts();
    void UpdateUndoRecording();
    void RecordUndoSnapshot();
    bool HasCopiedInspectorComponent() const;
    bool CanPasteInspectorComponent(const Component* destination = nullptr) const;
    const char* GetInspectorPasteLabel(const Component* destination = nullptr) const;
    void CopyInspectorComponent(const Component& component);
    bool PasteInspectorComponent(Component* destination = nullptr);
    bool ResetInspectorComponent(Component& component);
    void CommitUndoTransaction();
    bool RecordAssetUndoSnapshot(const std::string& absolutePath, bool recursive = false);
    uint64_t GetHistoryRevision() const { return m_HistoryRevision; }
    void AfterSceneRestoredFromHistory(bool restartUndoRecording = true);
    void UpdatePlayInputState();

    bool IsSceneDirty() const { return m_SceneDirty; }
    void CommandStartPlayMode() { StartPlayMode(); }
    void CommandStopPlayMode() { StopPlayMode(); }
    bool CaptureGameView(const std::string& file, std::string& error);
    /// Saves the whole editor window, as drawn at the end of the next frame.
    /// focus: a window to bring forward first; playMenu: show the Play target choice.
    /// playEmulator: start Play in the Emulator (build and run) first.
    void RequestWindowCapture(const std::string& file, const std::string& focus = {}, bool playMenu = false,
                              bool playEmulator = false) {
        m_PendingWindowCapture = file;
        m_CaptureFocusWindow = focus;
        m_CaptureFrames = 3;
        if (playMenu) m_OpenPlayTargetMenu = true;
        if (playEmulator) m_StartEmulatorPlayRequested = true;
    }
    bool CaptureSceneView(const std::string& file, const Camera& camera, int width, int height, bool sceneView, std::string& error);
    /// Render only the UI of `uiScene` (e.g. a ui.preview copy) over a solid background.
    bool CaptureUiScene(Scene& uiScene, const std::string& file, int width, int height,
                        const glm::vec4& background, std::string& error);
    Camera CommandSceneCamera() const { return m_SceneCamera.GetCamera(); }
    void CommandSetPreview(bool enabled) { m_CommandPreview = enabled; }
    void CommandMarkSceneDirty() {
        if (m_CommandPreview) return;
        m_SceneDirty = true;
        m_SceneDirtyCheckPending = true;
    }
    void CommandRefreshSceneDirtyState() { UpdateSceneDirtyState(); }
    bool CommandSaveScene(std::string& outError);
    bool CommandOpenScene(const std::string& absolutePath, bool saveCurrent, std::string& outError);
    bool HasSceneSaveConfirmation() const { return m_PendingSceneAction != SceneAction::None; }
    nlohmann::json InspectSceneSaveConfirmation() const;
    bool CommandRespondSceneSaveConfirmation(const std::string& action, std::string& outError);
    /// Select an entity changed by the live CLI session and reveal it in Scene View.
    void CommandRevealEntity(uint32_t entityId, bool frameInSceneView);
    bool CommandUndo(std::string& outError);
    bool CommandRedo(std::string& outError);
    /// GLFW close callback: return true to cancel window close (show save prompt).
    bool OnWindowCloseRequested();

    Engine* GetEngine() const { return m_Engine; }

    void ClearEntitySelection();
    /// Apply reference clicks next frame, after the current Inspector has finished.
    void QueueReferenceSelection(uint32_t entityId);
    void QueueReferenceSelection(const std::string& assetPath);

    /// Opens/focuses the docked Animator Controller graph.
    void OpenAnimatorControllerWindow(const std::string& projectRelPath);
    /// Load a scene file (absolute path). Stops play mode unless restartPlayIfWasActive.
    void LoadSceneFromPath(const std::string& absolutePath, bool restartPlayIfWasActive = false);
    const std::string& GetSceneFilePath() const { return m_SceneFilePath; }

    void OpenBuildSettings();
    EditorBuildSettings& GetBuildSettings() { return *m_BuildSettings; }
    /// A game view outside the editor's own Game View (the Emulator panel):
    /// while it has focus, game input follows the editor's PS1 bindings and
    /// editor shortcuts are off; clicking it captures the mouse like the Game
    /// View in Play (Esc releases). Call each frame it is drawn.
    void SetExternalGameViewState(bool focused, bool requestCursorLock);
    bool IsExternalGameViewCursorLocked() const { return m_ExternalCursorLocked; }
    /// Play Focused / Play Maximized, shared by the Game View and the Emulator.
    GameViewPlayMode GetPlayMode() const { return m_GameViewSettings.playMode; }
    void SetPlayMode(GameViewPlayMode mode) {
        if (m_GameViewSettings.playMode == mode) return;
        m_GameViewSettings.playMode = mode;
        SaveEditorSettings();
    }
    /// The Statistics toggle, shared by the Game View and the Emulator.
    bool GetShowStatistics() const { return m_GameViewSettings.showStatistics; }
    void SetShowStatistics(bool show) {
        if (m_GameViewSettings.showStatistics == show) return;
        m_GameViewSettings.showStatistics = show;
        SaveEditorSettings();
    }
    /// The editor workspace below the toolbar, which maximized views cover.
    ImVec2 GetEditorContentMin() const { return m_EditorContentMin; }
    ImVec2 GetEditorContentSize() const { return m_EditorContentSize; }

    const std::string& GetAnimatorControllerWindowPath() const { return m_AnimatorControllerWindowPath; }
    /// FBX model path from a scene Animator using this controller (for clip picker).
    std::string FindModelPathForController(const std::string& controllerRelPath) const;

    AssetBrowserPanel* GetAssetBrowser() { return m_AssetBrowser.get(); }
    void FocusDockedWindow(const char* windowName);
    void OpenAnimationWindow();
    void OpenAnimationClipWindow(const std::string& projectRelPath);

    struct AnimationKeyframe {
        int frame = 0;
        glm::vec3 position{ 0.0f };
        glm::vec3 rotation{ 0.0f };
        glm::vec3 scale{ 1.0f };
    };
    struct AnimationWindowState {
        std::string clipPath; // project-relative .nanim
        std::string clipName = "New Animation";
        std::string clipSourcePath;
        std::string controllerStateName;
        uint32_t targetEntityId = 0;
        uint32_t followedSelectionEntityId = 0xFFFFFFFFu;
        std::string followedControllerPath;
        int frame = 0;
        int fps = 30;
        int lengthFrames = 60;
        int selectedKeyFrame = -1;
        bool clipReadOnly = false;
        bool keyClipboardValid = false;
        AnimationKeyframe keyClipboard{};
        bool record = false;
        bool preview = false;
        bool playing = false;
        double lastTick = 0.0;
        bool recordBaselineValid = false;
        uint32_t recordBaselineEntityId = 0;
        glm::vec3 recordBaselinePosition{ 0.0f };
        glm::vec3 recordBaselineRotation{ 0.0f };
        glm::vec3 recordBaselineScale{ 1.0f };
        std::vector<AnimationKeyframe> keys;
    };

private:
    bool m_CommandPreview = false;
    bool CaptureFramebuffer(Framebuffer& fbo, const std::string& file, std::string& error);
    void SetupDockspace();
    void ApplyDockLayout(DockLayoutPreset preset, ImGuiID dockspaceId);
    void RegisterSettingsHandler();
    bool HasSavedLayout() const;
    void RequestDockLayoutApply();
    void ResetDockLayout();
    void CollectDockTabSelections();
    void ApplySavedTabSelections();
    void ApplyLoadedTabIdsToNodes();
    void EnsureSceneViewTabSelected();
    void EnsureProjectTabSelected();
    void EnsureAnimatorControllerDocked();
    void DrawSceneViewConsolePanels();
    static ImGuiID CalcWindowTabId(const char* windowName);
    std::string GetSceneConsolePreferredTab() const;
    
    // Panels
    void DrawSceneViewPanel();
    void DrawGameViewPanel(bool maximized = false);
    void DrawPlayerModeUI();
    void StartPlayMode(bool saveConfirmed = false);
    void StopPlayMode();
    void DrawGameViewToolbar();
    void DrawGameViewGizmos(const ImVec2& imageMin, const ImVec2& imageSize,
                            const Camera& camera, uint32_t activeCameraId);
    void DrawViewportGizmos(const ImVec2& imageMin, const ImVec2& imageSize,
                            const Camera& camera, uint32_t excludeCameraId = 0);
    void DrawHierarchyPanel();
    void DrawHierarchyEntityNode(class Entity& entity);
    void DrawHierarchyContextMenu(class Entity* parentForNew);
    class Entity* CreateLight(class Entity* parentForNew, const glm::vec3& worldPosition, LightType type);
    class Entity* CreatePostProcessVolume(class Entity* parentForNew);
    class Entity* CreateCamera(class Entity* parentForNew);
    class Entity* CreateFirstPersonController(class Entity* parentForNew);
    class Entity* CreateUICanvas(class Entity* parentForNew);
    class Entity* CreateUIImage(class Entity* canvasParent);
    class Entity* CreateUIText(class Entity* canvasParent);
    class Entity* CreateUIButtonGroup(class Entity* canvasParent);
    class Entity* CreateUIButton(class Entity* parentOrCanvas);
    class Entity* CreateUIAudioSpectrum(class Entity* canvasParent);
    void DrawUITextureSlot(class UIImageComponent& image);
    void DrawUIButtonBackgroundSlot(class UIButtonComponent& button);
    void DrawUIButtonGroupCursorSlot(class UIButtonGroupComponent& group);
    void DrawCreateComponentScriptForm(const std::vector<class Entity*>& entities, const char* suggestedName);
    std::vector<std::string> CollectProjectScripts() const;
    void DrawInspectorPanel();
    void DrawMipsScriptAssetInspector(const std::string& projectRelPath);
    void DrawFontAssetInspector(const std::string& projectRelPath);
    void DrawMipsScriptIdeActions(const std::string& projectRelPath);
    void DrawMipsScriptIdeMenuItems(const std::string& projectRelPath);
    void DrawAnimatorControllerPanel();
    void DrawAnimationPanel();
    void DrawConsolePanel();
    void DrawCanvasViewPanel();
    void EnsureCanvasViewDocked();
    /// Hierarchy selection: show the Canvas tab for UI, the Scene View otherwise.
    void FollowSelectionWithCanvasTab();
    void DrawProjectPanel();
    void DrawProModelerWindow();
    void DrawMainToolbar();
    void DrawMenuBarPlayButton();
    void DrawLayoutMenu();

    /// Drag-drop helpers
    void AcceptSceneViewDrops(const ImVec2& imageMin, const ImVec2& imageSize);
    bool HandleTerrainBrush(const ImVec2& imageMin, const ImVec2& imageSize, bool viewportHovered);
    bool HandleProModelerSubobjectPick(const ImVec2& imageMin, const ImVec2& imageSize, bool viewportHovered);
    bool DrawProModelerSubobjectGizmo(const ImVec2& imageMin, const ImVec2& imageSize, const Camera& camera);
    void DrawProModelerOverlay(const ImVec2& imageMin, const ImVec2& imageSize, const Camera& camera);
    bool RecenterProModelerPivot(class Entity& entity, struct ProModelerComponent& proModeler);
    bool DeleteSelectedProModelerFaces();
    void ClearProModelerSelection();
    void AcceptPrefabDrop();
    void SpawnModelFromProjectAsset(const std::string& projectRelPath,
                                    const ImVec2* viewMin = nullptr,
                                    const ImVec2* viewSize = nullptr);
    void DispatchProjectAssetDrop(const std::string& projectRelPath,
                                  const ImVec2* viewMin = nullptr,
                                  const ImVec2* viewSize = nullptr);
    void DrawMaterialSlot(struct MeshRendererComponent& mr);
    void DrawMaterialSlot(struct SkinnedMeshRendererComponent& mr);
    void DrawMaterialAssetInspector(const std::string& projectRelPath);

    void RenderSceneToFramebuffer(Framebuffer& fbo, const Camera& camera, ImVec2 size,
                                  uint32_t highlightEntityId = 0, uint32_t activeCameraEntityId = 0,
                                  bool sceneView3D = false, int layoutWidth = 0, int layoutHeight = 0);
    void ApplyPostProcessVolumeSettings(struct PS1Settings& settings);
    const Texture* ResolvePrerenderedBackgroundTexture(uint32_t cameraEntityId);
    void HandleSceneViewControls(bool viewportHovered);
    void DrawGizmoToolbar();
    /// Vertical transform-tool strip floating over the Scene View (Unity-style
    /// overlay). Returns true while the mouse is over it, so the scene below
    /// neither picks nor starts a gizmo drag.
    bool DrawSceneToolStrip(ImVec2 imageMin, ImVec2 imageSize);
    void DrawRenderModeSelector(EditorToolbar& toolbar);
    void DrawGizmoControls(const ImVec2& imageMin, const ImVec2& imageSize, const Camera& camera);
    void DrawCameraFrustumGizmo(const ImVec2& imageMin, const ImVec2& imageSize,
                                const Camera& camera, uint32_t excludeCameraId = 0);
    void DrawCanvasGizmo(const ImVec2& imageMin, const ImVec2& imageSize, const Camera& camera);
    void DrawColliderGizmos(const ImVec2& imageMin, const ImVec2& imageSize, const Camera& camera);
    void DrawMeshSubdivisionPreview(const ImVec2& imageMin, const ImVec2& imageSize,
                                    const Camera& camera);
    void DrawLightGizmos(const ImVec2& imageMin, const ImVec2& imageSize, const Camera& camera);
    void FrameEntityInSceneView(class Entity& entity);
    void SyncSelectedCameraFromTransform(Entity* entity);
    void SyncPhysicsAfterTransformEdit(Entity* entity);

    Entity* GetSelectedEntity();
    bool IsEntitySelected(uint32_t entityId) const;
    glm::vec3 GetSceneViewSpawnPosition() const;
    void PlaceNewSceneEntity(class Entity& entity, class Entity* parentForNew = nullptr);
    void SelectSingleEntity(uint32_t entityId);
    void QueueHierarchyReveal(uint32_t entityId);
    void SyncAnimatorWindowToSelectedEntity();
    void HandleHierarchySelection(uint32_t entityId);
    void CollectHierarchyOrder(class Entity& entity, std::vector<uint32_t>& out) const;
    std::vector<uint32_t> GetSelectedHierarchyRootIDs(uint32_t fallbackId) const;
    void QueueHierarchyReparent(const std::vector<uint32_t>& childIds, uint32_t parentId);
    void CreateEmptyParentForSelection();

    Engine* m_Engine;
    Entity* m_PendingHierarchyDelete = nullptr;
    std::vector<uint32_t> m_PendingHierarchyDeleteIDs;
    std::vector<uint32_t> m_PendingReparentChildren;
    uint32_t m_PendingReparentParent = 0; // 0 = unparent
    uint32_t m_PendingReparentSibling = 0; // 0 = append
    bool m_PendingReparentAfterSibling = false;
    EditorSceneCamera m_SceneCamera;
    Framebuffer m_SceneViewFBO;
    Framebuffer m_CanvasViewFBO;
    struct CanvasViewState {
        enum DragMode { DragNone, DragMove, DragResize };
        uint32_t canvasId = 0;
        float zoom = 0.0f; ///< 0 = fit
        ImVec2 pan{ 0.0f, 0.0f };
        DragMode dragMode = DragNone;
        int dragCorner = -1;
        uint32_t dragEntityId = 0;
        uint32_t dragSerial = 0;
        ImVec2 dragStartMouse{ 0.0f, 0.0f };
        glm::vec2 startAnchored{ 0.0f };
        glm::vec2 startSizeDelta{ 0.0f };
        glm::vec2 startRectMin{ 0.0f }; ///< layout rect at drag start
        glm::vec2 startRectMax{ 0.0f };
    } m_CanvasView;
    bool m_CanvasViewDockEnsured = false;
    Framebuffer m_GameViewFBO;
    std::unordered_map<std::string, std::shared_ptr<Texture>> m_PrerenderedBackgroundTextures;
    Camera m_FallbackGameCamera;
    GameViewSettings m_GameViewSettings;
    RenderStatistics m_GameViewStatistics;
    bool m_GameViewFrameValid = false;
    bool m_GamePointerPressed = false, m_GamePointerReleased = false;
    ImVec2 m_EditorContentMin{}, m_EditorContentSize{};
    bool m_GameViewMaximized = false;
    bool m_GameViewWasMaximized = false;
    
    // State
    bool m_SceneViewHovered = false;
    bool m_SceneViewFocused = false;
    float m_LastSceneViewAspect = 16.0f / 9.0f;
    /// Top-left of the rendered Scene View image (anchors the ProModeler overlay).
    ImVec2 m_SceneViewImageMin{ 0.0f, 0.0f };
    ImVec2 m_SceneViewImageSize{ 0.0f, 0.0f };
    bool m_SceneViewImageValid = false;
    /// Platform window hosting the Scene View; the ProModeler overlay stays in it.
    ImGuiID m_SceneViewViewportId = 0;
    uint32_t m_SelectedEntityID = 0;
    uint32_t m_PendingReferenceEntityID = 0;
    std::string m_PendingReferenceAssetPath;
    uint32_t m_PendingSelectedEntityID = 0;
    std::unordered_set<uint32_t> m_PendingSelectedEntityIDs;
    std::unordered_set<uint32_t> m_SelectedEntityIDs;
    uint32_t m_HierarchySelectionAnchor = 0;
    uint32_t m_PendingHierarchyClickEntityID = 0;
    uint32_t m_PendingHierarchyRevealEntityID = 0;
    std::unordered_set<uint32_t> m_PendingHierarchyExpansionIDs;
    std::vector<uint32_t> m_HierarchyOrder;
    std::vector<uint32_t> m_HierarchyClipboardEntityIDs;
    std::unique_ptr<EditorComponentClipboard> m_ComponentClipboard;
    ImGuizmo::OPERATION m_GizmoOperation = ImGuizmo::TRANSLATE;
    /// Tool strip position relative to the Scene View image; dragged by its grip.
    ImVec2 m_SceneToolStripOffset{ 8.0f, 8.0f };
    /// Right edge of the strip last frame, so other overlays open beside it.
    float m_SceneToolStripRight = 0.0f;
    /// Mouse over a Scene View overlay (tool strip or orientation gizmo).
    bool m_SceneToolStripHovered = false;
    /// Orientation-gizmo view change, eased over a few frames.
    struct ViewSnap { bool active = false; float t = 0.0f, fromYaw = 0.0f, fromPitch = 0.0f, toYaw = 0.0f, toPitch = 0.0f; };
    ViewSnap m_ViewSnap;
    /// Terrain brush stroke in progress (left button held after a press on the terrain).
    bool m_TerrainStrokeActive = false;
    glm::vec3 m_TerrainStrokeLast{ 0.0f };
    /// Where the ProModeler overlay was last left, relative to the Scene View image.
    ImVec2 m_ProModelerOverlayOffset{ 0.0f, 0.0f };
    bool m_ProModelerOverlayPlaced = false;
    ImGuizmo::MODE m_GizmoMode = ImGuizmo::LOCAL;
    int m_ProModelerEditMode = 0; // 0=object, 1=vertex, 2=edge, 3=face
    uint32_t m_ProModelerSelectionEntityID = 0;
    std::vector<uint32_t> m_ProModelerSelectedVertices;
    std::vector<std::pair<uint32_t, uint32_t>> m_ProModelerSelectedEdges;
    std::vector<size_t> m_ProModelerSelectedFaceTriangles;
    bool m_ProModelerSelectionIsExtrudedCap = false;

    DockLayoutPreset m_DockLayoutPreset = DockLayoutPreset::ClassicEditor;
    ImGuiID m_SceneConsoleDockNodeId = 0;
    ImGuiID m_ProjectDockNodeId = 0;
    bool m_ForceSceneViewTab = false;
    bool m_ForceProjectTab = false;
    bool m_PendingDockLayoutApply = false;
    bool m_PendingDockLayoutReset = false;
    bool m_DockLayoutInitialized = false;
    std::string m_LayoutIniPath;
    std::unordered_map<ImGuiID, std::string> m_LoadedTabSelections;
    std::unordered_map<ImGuiID, std::string> m_SavedTabSelections;
    bool m_InitialTabSelectionRestored = false;
    bool m_SceneCameraRestoredFromSettings = false;
    bool m_PendingSceneCamPivot = false;
    glm::vec3 m_PendingSceneCamPivotPos{ 0.0f, 0.0f, 0.0f };
    float m_PendingSceneCamDistance = 8.0f;
    float m_PendingSceneCamYaw = -135.0f;
    float m_PendingSceneCamPitch = 30.0f;
    std::string m_PendingAssetBrowserFolder;
    std::vector<std::string> m_PendingAssetBrowserTreeExpanded;

    RenderMode m_SceneRenderMode = RenderMode::Shaded;

    bool m_IsPlaying = false;
    EditorPlaySession m_PlaySession;
    EditorUndoStack m_PrePlayUndoStack;
    std::string m_PrePlaySavedFingerprint;
    std::unordered_set<uint32_t> m_PrePlaySelection;
    uint32_t m_PrePlaySelectedEntityID = 0;
    bool m_AutoPlayOnStart = false;
    bool m_AutoPlayTriggered = false;
    bool m_IsPaused = false;
    bool m_StepOneFrame = false;
    int m_PlaySetupStep = -1;
    bool m_PlaySetupPresented = false;
    std::unique_ptr<EditorPlayPreparation> m_PlayPreparation;
    std::string RunPlaySetupStage(int stage);
    void DrawPlayLoading();
    bool m_GameViewHovered = false;
    bool m_GameViewFocused = false;
    bool m_PlayCursorLocked = false;
    bool m_ExternalViewFocused = false;
    std::string m_PendingWindowCapture, m_CaptureFocusWindow;
    int m_CaptureFrames = 0;
    void WriteWindowCapture();
    bool m_OpenPlayTargetMenu = false;
    bool m_StartEmulatorPlayRequested = false;
    int m_LastPlayTarget = 0; // 0 = Game View, 1 = Emulator
    void DrawPlayTargetDialog();
    bool IsEmulatorPlayActive();
    void StartEmulatorPlay();
    void StopAnyPlay();
    void TogglePauseAnyPlay();
    bool m_ExternalCursorLocked = false;
    std::string m_PlaySetupError;
    bool m_CursorOwnsUI = false;
    int m_PreCaptureMouseFlags = 0;
    void SetMouseCaptureUI(bool captured);
    bool m_PlayShortcutSuppressUntilRelease = false;

    std::string m_SceneFilePath; // absolute path under project root
    void SaveScene();
    bool LoadScene(bool restartPlayIfWasActive = false);
    void LoadSceneFromPathUnchecked(const std::string& absolutePath, bool restartPlayIfWasActive);
    void FinishSceneLoad();
    void PersistEditorLastScene();

    void RefreshSavedSceneState();
    void UpdateSceneDirtyState();
    enum class SceneAction { None, Close, Restart, OpenScene, Play };
    bool RequestSceneSaveConfirmation(SceneAction action, const std::string& path = {},
                                      bool restartPlay = false);
    void ExecuteConfirmedSceneAction();
    void DrawSceneSaveConfirmation();
    void DrawFontRestartModal();

    std::string m_SceneSavedFingerprint;
    EditorUndoStack m_UndoStack;
    bool m_HadActiveEdit = false;
    uint64_t m_HistoryRevision = 0;
    uint64_t m_PointerEditGesture = 0;
    bool m_SceneDirtyCheckPending = false;
    bool m_SceneDirty = false;
    SceneAction m_PendingSceneAction = SceneAction::None;
    std::string m_PendingSceneActionPath;
    std::string m_SceneSaveConfirmationError;
    bool m_PendingSceneRestartPlay = false;
    bool m_OpenSceneSaveConfirmation = false;
    bool m_CloseSceneSaveConfirmation = false;
    bool m_ExecuteConfirmedSceneAction = false;
    bool m_OpenFontRestartModal = false;
    void TriggerRestart();

    std::unique_ptr<AssetBrowserPanel> m_AssetBrowser;
    EditorComponentPicker m_ComponentPicker;
    std::unique_ptr<EditorBuildSettings> m_BuildSettings;
    std::unique_ptr<Command::EditorCommandHost> m_CommandHost;
    char m_CommandInput[512]{};

    std::string m_AnimatorControllerWindowPath;
    bool m_AnimatorControllerDockEnsured = false;

    AnimationWindowState m_AnimationWindow;
    bool m_ShowAnimationWindow = false;
    bool LoadAnimationClipForWindow(const std::string& projectRelPath);
    bool SaveAnimationClipFromWindow(std::string* outError = nullptr);
    void EnsureAnimatorForAnimationWindowClip();
    void SampleAnimationWindowToEntity();
    void AddAnimationWindowKeyAtCurrentFrame();
    void DeleteAnimationWindowKeyAtCurrentFrame();

    // Toast / popup for "Build PS1" and "Build && Run" results invoked from the
    // main menu (otherwise the outcome never surfaces unless Build Settings is open).
    std::string m_BuildToastMessage;
    bool m_BuildToastSuccess = true;
    double m_BuildToastExpires = 0.0;
    void TriggerBuildToast(const std::string& message, bool success);
    void DrawBuildToast();

    // Font size / user preferences
    float m_FontSize = 0.0f; // 0 = not yet loaded
    EditorPreferences m_Preferences;
    EditorPreferencesWindow m_PreferencesWindow;
    void ApplyEditorPreferences();
    void DrawPreferencesWindow();
    void LoadEditorSettings();
    void SaveEditorSettings();
    void DrawPreferencesMenu();
};

} // namespace MipsyncEngine
