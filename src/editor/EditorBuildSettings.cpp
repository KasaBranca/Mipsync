#include "EditorBuildSettings.h"
#include "EditorExtensions.h"
#include "../build/PlayerBuild.h"
#include "../core/Engine.h"
#include "../core/Log.h"
#include "../core/MacPlatform.h"
#include "../core/MacProcess.h"
#include "../core/RuntimePaths.h"
#include "../ps1/Ps1Build.h"
#include "../ps1/Ps1Runner.h"
#include "../assets/AssetManager.h"
#include "EditorTheme.h"
#include "EditorAnimatorUi.h"
#include "EditorIconSet.h"
#include "EditorMenu.h"
#include "EditorPreferencesNativeWindow.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <cfloat>
#include <cstdio>
#include <algorithm>
#include <cwctype>
#include <cstring>
#include <filesystem>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#include <exdisp.h>
#include <shellapi.h>
#include <shlwapi.h>
#endif

namespace MipsyncEngine {

namespace fs = std::filesystem;

namespace {

std::string UnescapeBuildField(const std::string& value) {
    std::string decoded;
    decoded.reserve(value.size());
    bool escaped = false;
    for (char ch : value) {
        if (escaped) {
            decoded += ch == 'n' ? '\n' : ch;
            escaped = false;
        } else if (ch == '\\') {
            escaped = true;
        } else {
            decoded += ch;
        }
    }
    if (escaped)
        decoded += '\\';
    return decoded;
}

#ifdef _WIN32
std::wstring QuoteWindowsArgument(const std::wstring& value) {
    std::wstring quoted = L"\"";
    size_t backslashes = 0;
    for (wchar_t ch : value) {
        if (ch == L'\\') {
            ++backslashes;
            continue;
        }
        if (ch == L'\"') {
            quoted.append(backslashes * 2 + 1, L'\\');
            quoted += ch;
            backslashes = 0;
            continue;
        }
        quoted.append(backslashes, L'\\');
        backslashes = 0;
        quoted += ch;
    }
    quoted.append(backslashes * 2, L'\\');
    quoted += L'\"';
    return quoted;
}

std::wstring NormalizeExplorerPath(const fs::path& path) {
    std::error_code ec;
    fs::path normalized = fs::weakly_canonical(path, ec);
    if (ec)
        normalized = path.lexically_normal();
    std::wstring value = normalized.wstring();
    while (value.size() > 3 && (value.back() == L'\\' || value.back() == L'/'))
        value.pop_back();
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return value;
}

bool FocusExplorerWindowAt(const fs::path& folder) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitialize = SUCCEEDED(init);

    IShellWindows* shellWindows = nullptr;
    const HRESULT created = CoCreateInstance(
        CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_IShellWindows,
        reinterpret_cast<void**>(&shellWindows));
    if (FAILED(created) || !shellWindows) {
        if (uninitialize)
            CoUninitialize();
        return false;
    }

    const std::wstring wanted = NormalizeExplorerPath(folder);
    long count = 0;
    shellWindows->get_Count(&count);
    bool focused = false;
    for (long i = 0; i < count && !focused; ++i) {
        VARIANT index;
        VariantInit(&index);
        index.vt = VT_I4;
        index.lVal = i;
        IDispatch* dispatch = nullptr;
        if (FAILED(shellWindows->Item(index, &dispatch)) || !dispatch)
            continue;

        IWebBrowser2* browser = nullptr;
        const HRESULT queried = dispatch->QueryInterface(
            IID_IWebBrowser2, reinterpret_cast<void**>(&browser));
        dispatch->Release();
        if (FAILED(queried) || !browser)
            continue;

        BSTR locationUrl = nullptr;
        if (SUCCEEDED(browser->get_LocationURL(&locationUrl)) && locationUrl) {
            wchar_t decoded[32768]{};
            DWORD decodedLength = static_cast<DWORD>(std::size(decoded));
            if (SUCCEEDED(PathCreateFromUrlW(locationUrl, decoded, &decodedLength, 0)) &&
                NormalizeExplorerPath(fs::path(decoded)) == wanted) {
                SHANDLE_PTR nativeHandle = 0;
                if (SUCCEEDED(browser->get_HWND(&nativeHandle))) {
                    const HWND window = reinterpret_cast<HWND>(nativeHandle);
                    if (IsIconic(window))
                        ShowWindow(window, SW_RESTORE);
                    ShowWindow(window, SW_SHOW);
                    BringWindowToTop(window);
                    SetForegroundWindow(window);
                    focused = true;
                }
            }
            SysFreeString(locationUrl);
        }
        browser->Release();
    }

    shellWindows->Release();
    if (uninitialize)
        CoUninitialize();
    return focused;
}
#elif defined(__APPLE__)
std::string ReadAvailable(int fd) {
    std::string result;
    char buffer[4096];
    for (ssize_t count; (count = read(fd, buffer, sizeof(buffer))) > 0;)
        result.append(buffer, static_cast<size_t>(count));
    return result;
}
#endif

// Shows a folder in the host's file manager.
void RevealFolder(const fs::path& folder) {
#ifdef _WIN32
    if (!FocusExplorerWindowAt(folder))
        ShellExecuteW(nullptr, L"explore", folder.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    MacProcess::Launch({"/usr/bin/open", folder.native()});
#else
    (void)folder;
#endif
}

} // namespace

EditorBuildSettings::EditorBuildSettings(Engine* engine) : m_Engine(engine) {
    ReloadFromDisk();
}

EditorBuildSettings::~EditorBuildSettings() {
    CancelBuildProcess();
}

void EditorBuildSettings::ReloadFromDisk() {
    m_Project = ProjectInfo{};
    m_Ps1Prefs = {};
    std::string err;
    Ps1::LoadEditorPrefs(m_Ps1Prefs, err);
    if (!err.empty())
        MIPSYNC_WARN("Editor prefs: {}", err);

    if (!m_Engine)
        return;
    m_Project.path = m_Engine->GetProjectPath();
    if (!Project::LoadFromDir(m_Project.path, m_Project, err))
        MIPSYNC_WARN("Build settings: could not load project: {}", err);
}

bool EditorBuildSettings::SaveProject(std::string& outError) {
    if (m_Project.path.empty()) {
        outError = "No project path.";
        return false;
    }
    if (m_Project.player.productName.empty())
        m_Project.player.productName = m_Project.name;
    if (m_Project.player.scenesInBuild.empty())
        m_Project.player.scenesInBuild.push_back(m_Project.defaultScene);
    m_Project.player.startupSceneIndex = 0;
    if (m_Engine && !m_Engine->GetEditor().RecordAssetUndoSnapshot(
        PathUtf8::ToString(PathUtf8::FromString(m_Project.path) / Project::kProjectFile))) {
        outError = "Cannot record build settings edit"; return false;
    }
    return Project::SaveToDir(m_Project, outError);
}

bool EditorBuildSettings::SaveEditorPrefs(std::string& outError) {
    return Ps1::SaveEditorPrefs(m_Ps1Prefs, outError);
}

void EditorBuildSettings::ScanScenesFolder() {
    if (m_Project.path.empty())
        return;
    const fs::path scenesDir = PathUtf8::FromString(m_Project.path) / "scenes";
    std::error_code ec;
    if (!fs::is_directory(scenesDir, ec))
        return;

    for (const auto& entry : fs::directory_iterator(scenesDir, ec)) {
        if (!entry.is_regular_file(ec))
            continue;
        if (entry.path().extension() != ".nscene")
            continue;
        const std::string rel =
            PathUtf8::ToString(fs::path("scenes") / entry.path().filename());
        AddScenePath(rel);
    }
}

void EditorBuildSettings::AddScenePath(const std::string& projectRelative) {
    if (projectRelative.empty())
        return;
    if (std::find(m_Project.player.scenesInBuild.begin(), m_Project.player.scenesInBuild.end(),
                  projectRelative) != m_Project.player.scenesInBuild.end())
        return;
    m_Project.player.scenesInBuild.push_back(projectRelative);
    AutoSaveProject();
}

namespace {
using namespace AnimatorUi;

#ifdef _WIN32
// Native "open file" dialog; returns UTF-8 path or empty when cancelled.
std::string BrowseForFile(const wchar_t* filter, const std::string& current) {
    wchar_t buffer[MAX_PATH * 4]{};
    if (!current.empty()) {
        const std::wstring wide = PathUtf8::FromString(current).wstring();
        wcsncpy_s(buffer, wide.c_str(), _TRUNCATE);
    }
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buffer;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buffer));
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return {};
    return PathUtf8::ToString(fs::path(buffer));
}
#elif defined(__APPLE__)
std::string BrowseForFile(const wchar_t*, const std::string&) {
    return MacPlatform::OpenFileDialog();
}
#endif

// Label-left row for the settings cards; controls fill the right column.
template <typename DrawControl>
bool CardRow(const char* label, const char* help, float contentW, DrawControl&& drawControl, bool first) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float padX = 14.0f, padY = 9.0f;
    const ImVec2 rowMin = ImGui::GetCursorScreenPos();
    if (!first)
        dl->AddLine(ImVec2(rowMin.x + padX, rowMin.y), ImVec2(rowMin.x + contentW - padX, rowMin.y),
                    U32(UiTokens::Border));
    const float labelW = std::clamp(std::floor(contentW * 0.34f), 110.0f, 190.0f);
    const float frameH = ImGui::GetFrameHeight();
    ImGui::PushID(label);
    ImGui::SetCursorScreenPos(ImVec2(rowMin.x + padX, rowMin.y + padY + ImGui::GetStyle().FramePadding.y));
    ImGui::PushTextWrapPos(rowMin.x + padX + labelW - 8.0f);
    ImGui::TextUnformatted(label);
    ImGui::PopTextWrapPos();
    float bottom = ImGui::GetItemRectMax().y + ImGui::GetStyle().FramePadding.y;
    ImGui::SetCursorScreenPos(ImVec2(rowMin.x + padX + labelW, rowMin.y + padY));
    const float controlW = contentW - padX * 2.0f - labelW;
    ImGui::BeginGroup();
    ImGui::PushItemWidth(controlW);
    const bool changed = drawControl(controlW);
    ImGui::PopItemWidth();
    if (help && help[0]) {
        ImGui::PushTextWrapPos(rowMin.x + contentW - padX);
        ImGui::PushStyleColor(ImGuiCol_Text, UiTokens::TextTertiary);
        ImGui::TextUnformatted(help);
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
    }
    ImGui::EndGroup();
    bottom = std::max(bottom, std::max(ImGui::GetItemRectMax().y, rowMin.y + padY + frameH));
    ImGui::SetCursorScreenPos(ImVec2(rowMin.x, bottom + padY));
    ImGui::Dummy(ImVec2(contentW, 0));
    ImGui::PopID();
    return changed;
}

// Rounded card whose background is drawn behind content submitted between Begin/End.
struct Card {
    ImDrawList* dl = nullptr;
    ImDrawListSplitter splitter;
    ImVec2 min{};
    float width = 0.0f;
    void Begin(const char* caption, float contentW, const char* note = nullptr) {
        dl = ImGui::GetWindowDrawList();
        width = contentW;
        if (caption) {
            ImGui::PushFont(EditorTheme::FontMedium());
            ImGui::TextColored(UiTokens::TextSecondary, "%s", caption);
            ImGui::PopFont();
            if (note) {
                ImGui::SameLine(0, 8);
                ImGui::TextColored(UiTokens::TextTertiary, "%s", note);
            }
            ImGui::Dummy(ImVec2(0, 2));
        }
        splitter.Split(dl, 2);
        splitter.SetCurrentChannel(dl, 1);
        min = ImGui::GetCursorScreenPos();
    }
    void End() {
        const ImVec2 max(min.x + width, ImGui::GetCursorScreenPos().y);
        splitter.SetCurrentChannel(dl, 0);
        dl->AddRectFilled(min, max, U32(UiTokens::BgSecondary), EditorTheme::ShapeCornerLarge);
        splitter.Merge(dl);
        ImGui::Dummy(ImVec2(0, 14));
    }
};

bool TextField(const char* id, std::string& value, const char* hint = nullptr) {
    char buffer[512]{};
    std::strncpy(buffer, value.c_str(), sizeof(buffer) - 1);
    const bool edited = hint ? ImGui::InputTextWithHint(id, hint, buffer, sizeof(buffer))
                             : ImGui::InputText(id, buffer, sizeof(buffer));
    if (edited) value = buffer;
    return edited;
}

// Primary (brand) / secondary push button with optional icon.
bool PushButton(const char* id, EditorIcon icon, const char* label, float width, bool primary) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = std::round(ImGui::GetFrameHeight() * 1.2f);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(width, h));
    const bool disabled = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) != 0;
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    ImVec4 face = primary ? UiTokens::Brand : UiTokens::BgTertiary;
    if (!disabled && held) face = primary ? UiTokens::BrandPressed : UiTokens::BgPressed;
    else if (!disabled && hovered) face = primary ? UiTokens::BrandHover : UiTokens::BgHover;
    if (disabled) face = UiTokens::WithAlpha(face, 0.45f);
    dl->AddRectFilled(min, max, U32(face), EditorTheme::ShapeCornerMedium);
    const ImVec4 fg = disabled ? UiTokens::TextDisabled : primary ? UiTokens::TextOnBrand : UiTokens::Text;
    const float iconSize = IconSize();
    const ImVec2 ts = ImGui::CalcTextSize(label);
    const float total = (icon != EditorIcon::Count ? iconSize + 6.0f : 0.0f) + ts.x;
    float x = std::floor((min.x + max.x - total) * 0.5f);
    const float cy = (min.y + max.y) * 0.5f;
    if (icon != EditorIcon::Count) {
        DrawEditorIcon(dl, icon, ImVec2(x + iconSize * 0.5f, cy), iconSize, U32(fg));
        x += iconSize + 6.0f;
    }
    dl->AddText(ImVec2(x, std::floor(cy - ts.y * 0.5f)), U32(fg), label);
    return clicked && !disabled;
}

std::string FileNameOf(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}
} // namespace

void EditorBuildSettings::DrawScenesInBuild() {
    const float contentW = ImGui::GetContentRegionAvail().x;
    auto& scenes = m_Project.player.scenesInBuild;
    const float btn = ImGui::GetFrameHeight();

    // Caption row with actions on the right.
    const ImVec2 capAt = ImGui::GetCursorScreenPos();
    ImGui::PushFont(EditorTheme::FontMedium());
    ImGui::TextColored(UiTokens::TextSecondary, "Scenes in Build");
    ImGui::PopFont();
    ImGui::SameLine(0, 8);
    ImGui::TextColored(UiTokens::TextTertiary, "The first scene loads at startup. Drag to reorder.");
    {
        const char* addLabel = "Add Open Scene";
        const char* scanLabel = "Scan scenes/";
        const float addW = LabelButtonWidth(addLabel), scanW = LabelButtonWidth(scanLabel);
        const float y = capAt.y - (btn - ImGui::GetTextLineHeight()) * 0.5f;
        ImGui::SetCursorScreenPos(ImVec2(capAt.x + contentW - addW - scanW - 4.0f, y));
        if (IconButton("##scan_scenes", EditorIcon::Search, ImVec2(scanW, btn),
                       "Add every .nscene in the scenes folder", scanLabel))
            ScanScenesFolder();
        ImGui::SameLine(0, 4);
        if (IconButton("##add_open_scene", EditorIcon::Plus, ImVec2(addW, btn),
                       "Add the scene that is open in the editor", addLabel)) {
            const std::string openScene = m_Engine->GetEditor().GetSceneFilePath();
            if (!openScene.empty())
                AddScenePath(AssetManager::Get().ToProjectRelative(openScene));
        }
        ImGui::SetCursorScreenPos(ImVec2(capAt.x, capAt.y + ImGui::GetTextLineHeightWithSpacing() + 4.0f));
    }

    Card card;
    card.Begin(nullptr, contentW);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float rowH = std::round(ImGui::GetFontSize() * 2.3f);
    const float iconSize = IconSize();
    int removeIndex = -1, moveFrom = -1, moveTo = -1;
    ImGui::Dummy(ImVec2(0, 4));
    for (int i = 0; i < static_cast<int>(scenes.size()); ++i) {
        ImGui::PushID(i);
        const ImVec2 rowMin(card.min.x + 4.0f, ImGui::GetCursorScreenPos().y);
        const float rowW = contentW - 8.0f;
        ImGui::SetCursorScreenPos(rowMin);
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("##scene_row", ImVec2(rowW, rowH));
        const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
        if (EditorMenu::BeginPopupContextItem("##scene_ctx")) {
            if (EditorMenu::MenuItem("Make Startup Scene", nullptr, false, i > 0)) { moveFrom = i; moveTo = 0; }
            if (EditorMenu::MenuItem("Move Up", nullptr, false, i > 0)) { moveFrom = i; moveTo = i - 1; }
            if (EditorMenu::MenuItem("Move Down", nullptr, false, i + 1 < static_cast<int>(scenes.size()))) { moveFrom = i; moveTo = i + 1; }
            ImGui::Separator();
            if (EditorMenu::MenuItem("Remove from Build")) removeIndex = i;
            EditorMenu::EndPopup();
        }
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
            ImGui::SetDragDropPayload("MIPSYNC_BUILD_SCENE", &i, sizeof(int));
            ImGui::EndDragDropSource();
        }
        const bool dragging = ImGui::GetDragDropPayload() && ImGui::GetDragDropPayload()->IsDataType("MIPSYNC_BUILD_SCENE");
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("MIPSYNC_BUILD_SCENE",
                                                                     ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
                moveFrom = *static_cast<const int*>(p->Data);
                moveTo = i;
            }
            dl->AddLine(ImVec2(rowMin.x + 6, rowMin.y), ImVec2(rowMin.x + rowW - 6, rowMin.y), U32(UiTokens::Brand), 2.0f);
            ImGui::EndDragDropTarget();
        }
        const ImVec2 rowMax(rowMin.x + rowW, rowMin.y + rowH);
        if (hovered && !dragging)
            dl->AddRectFilled(rowMin, rowMax, U32(UiTokens::BgRowHover), EditorTheme::ShapeCornerSmall);
        const float cy = rowMin.y + rowH * 0.5f;
        DrawEditorIcon(dl, EditorIcon::Grip, ImVec2(rowMin.x + 8.0f + iconSize * 0.4f, cy), std::round(iconSize * 0.8f),
                       U32(hovered ? UiTokens::IconSecondary : UiTokens::IconTertiary));
        char index[8];
        std::snprintf(index, sizeof(index), "%d", i);
        const ImVec2 is = ImGui::CalcTextSize(index);
        float x = rowMin.x + 16.0f + iconSize;
        dl->AddText(ImVec2(x + 14.0f - is.x, std::floor(cy - is.y * 0.5f)), U32(UiTokens::TextTertiary), index);
        x += 24.0f;
        DrawEditorIcon(dl, EditorIcon::Scene, ImVec2(x + iconSize * 0.5f, cy), iconSize, U32(UiTokens::IconSecondary));
        x += iconSize + 8.0f;
        const std::string& path = scenes[static_cast<size_t>(i)];
        const std::string name = FileNameOf(path);
        const ImVec2 ns = ImGui::CalcTextSize(name.c_str());
        dl->AddText(ImVec2(x, std::floor(cy - ns.y * 0.5f)), U32(UiTokens::Text), name.c_str());
        x += ns.x + 8.0f;
        if (i == 0) {
            const char* tag = "Startup";
            const ImVec2 tsz = ImGui::CalcTextSize(tag);
            const ImVec2 tmin(x, cy - tsz.y * 0.5f - 2.0f), tmax(x + tsz.x + 12.0f, cy + tsz.y * 0.5f + 2.0f);
            dl->AddRectFilled(tmin, tmax, U32(UiTokens::WithAlpha(UiTokens::Brand, 0.2f)), EditorTheme::ShapeCornerSmall);
            dl->AddText(ImVec2(tmin.x + 6.0f, tmin.y + 2.0f), U32(UiTokens::TextBrand), tag);
            x = tmax.x + 8.0f;
        }
        const float actionsW = btn * 1.0f + 6.0f;
        const float pathRight = rowMax.x - actionsW - 8.0f;
        if (path != name && pathRight - x > 40.0f) {
            ImGui::PushStyleColor(ImGuiCol_Text, UiTokens::TextTertiary);
            ImGui::RenderTextEllipsis(dl, ImVec2(x, std::floor(cy - ns.y * 0.5f)), ImVec2(pathRight, rowMax.y),
                                      pathRight, path.c_str(), nullptr, nullptr);
            ImGui::PopStyleColor();
        }
        if (hovered) {
            ImGui::SetCursorScreenPos(ImVec2(rowMax.x - btn - 6.0f, cy - btn * 0.5f));
            if (IconButton("##remove_scene", EditorIcon::Trash, ImVec2(btn, btn), "Remove from build", nullptr,
                           false, false, true))
                removeIndex = i;
        }
        ImGui::SetCursorScreenPos(ImVec2(card.min.x, rowMax.y));
        ImGui::Dummy(ImVec2(contentW, 0));
        ImGui::PopID();
    }
    if (scenes.empty()) {
        ImGui::SetCursorScreenPos(ImVec2(card.min.x + 14.0f, ImGui::GetCursorScreenPos().y + 6.0f));
        ImGui::TextColored(UiTokens::TextTertiary, "No scenes yet. Add the open scene or scan the scenes folder.");
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Dummy(ImVec2(0, 4));
    card.End();

    if (moveFrom >= 0 && moveTo >= 0 && moveFrom != moveTo) {
        std::string moved = scenes[static_cast<size_t>(moveFrom)];
        scenes.erase(scenes.begin() + moveFrom);
        scenes.insert(scenes.begin() + moveTo, std::move(moved));
        AutoSaveProject();
    }
    if (removeIndex >= 0) {
        scenes.erase(scenes.begin() + removeIndex);
        AutoSaveProject();
    }
}

void EditorBuildSettings::DrawPs1BuildSettings() {
    const float contentW = ImGui::GetContentRegionAvail().x;
    Card card;
    card.Begin("Player", contentW);
    bool first = true;
    CardRow("Product Name", "Names the executable and its output folder.", contentW, [&](float) {
        const bool edited = TextField("##product", m_Project.player.productName, m_Project.name.c_str());
        if (ImGui::IsItemDeactivatedAfterEdit()) AutoSaveProject();
        return edited;
    }, first);
    first = false;
    CardRow("Company Name", nullptr, contentW, [&](float) {
        const bool edited = TextField("##company", m_Project.player.companyName);
        if (ImGui::IsItemDeactivatedAfterEdit()) AutoSaveProject();
        return edited;
    }, first);
    const std::string product = m_Project.player.productName.empty() ? m_Project.name : m_Project.player.productName;
    const std::string output = m_Platform == 0 ? "Builds/PS1/" + product + "/out/PSX.EXE"
                                               : "Builds/" + std::string(kHostPlatformName) + "/" + product +
                                                     "/" + product + kExecutableSuffix;
    CardRow("Output", nullptr, contentW, [&](float w) {
        const float btn = ImGui::GetFrameHeight();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushStyleColor(ImGuiCol_Text, UiTokens::TextSecondary);
        ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(),
                                  ImVec2(at.x, at.y + ImGui::GetStyle().FramePadding.y),
                                  ImVec2(at.x + w - btn - 8.0f, at.y + btn), at.x + w - btn - 8.0f,
                                  output.c_str(), nullptr, nullptr);
        ImGui::PopStyleColor();
        ImGui::SetCursorScreenPos(ImVec2(at.x + w - btn, at.y));
        fs::path folder = PathUtf8::FromString(m_Project.path) /
                          (m_Platform == 0 ? fs::path("Builds/PS1") / PathUtf8::FromString(product) / "out"
                                           : fs::path("Builds") / kHostPlatformName / PathUtf8::FromString(product));
        std::error_code ec;
        const bool exists = fs::is_directory(folder, ec);
        ImGui::BeginDisabled(!exists);
        const std::string showLabel = std::string("Show in ") + kFileManagerName;
        if (IconButton("##open_output", EditorIcon::FolderOpen, ImVec2(btn, btn),
                       exists ? showLabel.c_str() : "Not built yet"))
            RevealFolder(folder);
        ImGui::EndDisabled();
        return false;
    }, false);
    card.End();
}

void EditorBuildSettings::DrawPs1EmulatorSettings() {
    const float contentW = ImGui::GetContentRegionAvail().x;
    Card card;
    card.Begin("Emulator", contentW, "Used by Build and Run only");
    bool dirty = false;
    auto pathRow = [&](const char* label, const char* help, std::string& value, const char* hint,
                       const wchar_t* filter, bool first) {
        CardRow(label, help, contentW, [&](float w) {
            const float btn = ImGui::GetFrameHeight();
            ImGui::SetNextItemWidth(w - btn - 4.0f);
            TextField("##path", value, hint);
            if (ImGui::IsItemDeactivatedAfterEdit()) dirty = true;
            ImGui::SameLine(0, 4);
            if (IconButton("##browse", EditorIcon::FolderOpen, ImVec2(btn, btn), "Browse...", nullptr, true)) {
#if defined(_WIN32) || defined(__APPLE__)
                const std::string picked = BrowseForFile(filter, value);
                if (!picked.empty()) { value = picked; dirty = true; }
#else
                (void)filter;
#endif
            }
            return false;
        }, first);
    };
    pathRow("Emulator", "Leave empty to use the bundled PCSX-Redux.", m_Ps1Prefs.emulatorPath,
            "Bundled PCSX-Redux", L"Programs (*.exe)\0*.exe\0All files\0*.*\0", true);
    pathRow("BIOS Override", "Optional retail BIOS dump. OpenBIOS is used when empty.", m_Ps1Prefs.biosPath,
            "OpenBIOS", L"BIOS images (*.bin;*.rom)\0*.bin;*.rom\0All files\0*.*\0", false);
    CardRow("Extra Arguments", nullptr, contentW, [&](float) {
        TextField("##extra", m_Ps1Prefs.extraArgs, "None");
        if (ImGui::IsItemDeactivatedAfterEdit()) dirty = true;
        return false;
    }, false);
    card.End();
    if (dirty) {
        std::string err;
        if (!SaveEditorPrefs(err)) MIPSYNC_WARN("{}", err);
    }
}

void EditorBuildSettings::Draw() {
    PollBuildProcess();
    DrawBuildProgressDialog();

    if (!m_Open)
        return;

    ImGuiWindowClass windowClass;
    windowClass.ClassId = ImGui::GetID("BuildSettingsStandalone");
    windowClass.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;
    windowClass.ViewportFlagsOverrideClear = ImGuiViewportFlags_NoDecoration;
    ImGui::SetNextWindowClass(&windowClass);
    const auto* mainViewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(mainViewport->WorkPos.x + mainViewport->WorkSize.x * .5f,
                                   mainViewport->WorkPos.y + mainViewport->WorkSize.y * .5f),
                            ImGuiCond_FirstUseEver, ImVec2(.5f, .5f));
    ImGui::SetNextWindowSize(ImVec2(860, 640), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(640, 420), ImVec2(FLT_MAX, FLT_MAX));
    const bool nativeCaption = (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0;
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (nativeCaption) flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, UiTokens::Bg);
    const bool visible = ImGui::Begin("Build Settings", &m_Open, flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    if (!visible) {
        ImGui::End();
        return;
    }
    if (nativeCaption) PreferencesNativeWindow::Apply(ImGui::GetWindowViewport());
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape) &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) && !ImGui::GetIO().WantTextInput)
        m_Open = false;

    const float fontSize = ImGui::GetFontSize();
    const float footerH = std::round(ImGui::GetFrameHeight() * 1.2f) + 24.0f;
    const float sidebarW = std::clamp(std::round(fontSize * 14.0f), 170.0f, 220.0f);
    const float bodyH = std::max(100.0f, ImGui::GetContentRegionAvail().y - footerH);

    // ── Platforms ─────────────────────────────────────────────────────────
    ImGui::PushStyleColor(ImGuiCol_ChildBg, UiTokens::BgSecondary);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 14.0f));
    ImGui::BeginChild("Platforms", ImVec2(sidebarW, bodyH), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 6.0f);
        ImGui::TextColored(UiTokens::TextTertiary, "Platform");
        ImGui::Dummy(ImVec2(0, 2));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float rowH = std::round(fontSize * 2.6f);
        const float iconSize = std::round(IconSize() * 1.1f);
        const struct { const char* name; const char* sub; EditorIcon icon; } platforms[] = {
            { "PlayStation", "PS1 executable / disc", EditorIcon::Gamepad },
            { kHostPlatformName, "PC native player", EditorIcon::Monitor },
        };
        for (int i = 0; i < 2; ++i) {
            ImGui::PushID(i);
            const ImVec2 min = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            if (ImGui::InvisibleButton("##platform", ImVec2(w, rowH))) m_Platform = i;
            const bool hovered = ImGui::IsItemHovered();
            const bool selected = m_Platform == i;
            const ImVec2 max(min.x + w, min.y + rowH);
            if (selected) dl->AddRectFilled(min, max, U32(UiTokens::BgSelected), EditorTheme::ShapeCornerSmall);
            else if (hovered) dl->AddRectFilled(min, max, U32(UiTokens::BgRowHover), EditorTheme::ShapeCornerSmall);
            DrawEditorIcon(dl, platforms[i].icon, ImVec2(min.x + 10.0f + iconSize * 0.5f, min.y + rowH * 0.5f), iconSize,
                           U32(selected ? UiTokens::Icon : UiTokens::IconSecondary));
            const float tx = min.x + 20.0f + iconSize;
            const float lh = ImGui::GetTextLineHeight();
            dl->AddText(ImVec2(tx, std::floor(min.y + rowH * 0.5f - lh - 1.0f)),
                        U32(selected ? UiTokens::Text : UiTokens::TextSecondary), platforms[i].name);
            dl->AddText(ImVec2(tx, std::floor(min.y + rowH * 0.5f + 1.0f)), U32(UiTokens::TextTertiary), platforms[i].sub);
            ImGui::PopID();
        }
        const char* note = "Changes save automatically";
        const ImVec2 ns = ImGui::CalcTextSize(note);
        const ImVec2 wp = ImGui::GetWindowPos(), wsz = ImGui::GetWindowSize();
        if (wp.y + wsz.y - ns.y - 14.0f > ImGui::GetCursorScreenPos().y + 8.0f)
            dl->AddText(ImVec2(wp.x + 16.0f, wp.y + wsz.y - ns.y - 14.0f), U32(UiTokens::TextTertiary), note);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(ImGui::GetItemRectMax().x - 0.5f, ImGui::GetItemRectMin().y),
                                        ImVec2(ImGui::GetItemRectMax().x - 0.5f, ImGui::GetItemRectMax().y),
                                        U32(UiTokens::Border));
    ImGui::SameLine(0, 0);

    // ── Settings ──────────────────────────────────────────────────────────
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(26.0f, 20.0f));
    ImGui::BeginChild("BuildBody", ImVec2(0, bodyH), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    {
        ImGui::PushFont(EditorTheme::FontSemiBold(), std::round(fontSize * 1.35f));
        ImGui::TextUnformatted(m_Platform == 0 ? "PlayStation" : kHostPlatformName);
        ImGui::PopFont();
        ImGui::TextColored(UiTokens::TextTertiary, "%s",
                           m_Platform == 0 ? "Builds a PS1 executable you can run in an emulator or burn to disc."
                                           : (std::string("Builds a native ") + kHostPlatformName +
                                              " player for quick testing on PC.").c_str());
        ImGui::Dummy(ImVec2(0, 12));
        DrawScenesInBuild();
        DrawPs1BuildSettings();
        if (m_Platform == 0) DrawPs1EmulatorSettings();
    }
    ImGui::EndChild();

    // ── Footer: status + build actions ───────────────────────────────────
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 fmin = ImGui::GetCursorScreenPos();
        const float fw = ImGui::GetWindowWidth();
        dl->AddRectFilled(fmin, ImVec2(fmin.x + fw, fmin.y + footerH), U32(UiTokens::BgSecondary));
        dl->AddLine(ImVec2(fmin.x, fmin.y + 0.5f), ImVec2(fmin.x + fw, fmin.y + 0.5f), U32(UiTokens::Border));
        const float bh = std::round(ImGui::GetFrameHeight() * 1.2f);
        const float by = fmin.y + std::floor((footerH - bh) * 0.5f);
        float right = fmin.x + fw - 16.0f;
        ImGui::BeginDisabled(m_BuildInProgress);
        auto placeButton = [&](const char* id, EditorIcon icon, const char* label, bool primary) {
            const float w = LabelButtonWidth(label) + 12.0f;
            right -= w;
            ImGui::SetCursorScreenPos(ImVec2(right, by));
            right -= 8.0f;
            return PushButton(id, icon, label, w, primary);
        };
        std::string msg;
        if (m_Platform == 0) {
            if (placeButton("##build_run", EditorIcon::Play, "Build and Run", true)) RunBuildAndRun(msg);
            if (placeButton("##build_ps1", EditorIcon::Hammer, "Build", false)) RunBuild(msg);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Build PSX.EXE and show its folder");
        } else {
            if (placeButton("##build_pc", EditorIcon::Hammer, "Build", true)) RunPcNativeBuild(msg);
        }
        ImGui::EndDisabled();

        // Last result.
        const float lx = fmin.x + 18.0f;
        const float cy = fmin.y + footerH * 0.5f;
        const float iconSize = IconSize();
        if (m_BuildInProgress) {
            const char* stage = m_BuildStage.empty() ? "Building..." : m_BuildStage.c_str();
            dl->AddText(ImVec2(lx, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), U32(UiTokens::TextSecondary), stage);
        } else if (!m_LastBuildMessage.empty() || m_BuildFinished) {
            const ImVec4 color = m_LastBuildOk ? UiTokens::Success : UiTokens::Danger;
            DrawEditorIcon(dl, m_LastBuildOk ? EditorIcon::CheckCircle : EditorIcon::XCircle,
                           ImVec2(lx + iconSize * 0.5f, cy), iconSize, U32(color));
            std::string text = m_LastBuildOk ? "Last build succeeded" : "Last build failed";
            const std::string firstLine = m_LastBuildMessage.substr(0, m_LastBuildMessage.find('\n'));
            if (!firstLine.empty()) text += "  \xC2\xB7  " + firstLine;
            const float tx = lx + iconSize + 8.0f;
            ImGui::PushStyleColor(ImGuiCol_Text, UiTokens::TextSecondary);
            ImGui::RenderTextEllipsis(dl, ImVec2(tx, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)),
                                      ImVec2(right - 8.0f, fmin.y + footerH), right - 8.0f, text.c_str(), nullptr, nullptr);
            ImGui::PopStyleColor();
            ImGui::SetCursorScreenPos(ImVec2(lx, cy - 10.0f));
            ImGui::InvisibleButton("##last_build", ImVec2(std::max(1.0f, right - 8.0f - lx), 20.0f));
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && !m_LastBuildMessage.empty())
                ImGui::SetTooltip("%s", m_LastBuildMessage.c_str());
        } else {
            dl->AddText(ImVec2(lx, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), U32(UiTokens::TextTertiary),
                        "Not built yet");
        }
        ImGui::SetCursorScreenPos(ImVec2(fmin.x, fmin.y + footerH));
        ImGui::Dummy(ImVec2(0, 0));
    }

    ImGui::End();
}

void EditorBuildSettings::DrawBuildProgressDialog() {
    if (m_BuildDialogRequested) {
        ImGui::OpenPopup("Build Progress");
        m_BuildDialogRequested = false;
    }

    ImGui::SetNextWindowSize(ImVec2(580.0f, 0.0f), ImGuiCond_Appearing);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 20.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, EditorTheme::ShapeCornerLarge);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, UiTokens::BgSecondary);
    m_BuildDialogVisible = ImGui::BeginPopupModal("Build Progress", nullptr,
                                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    if (!m_BuildDialogVisible) {
        m_BuildDialogCloseRequested = false;
        return;
    }

    if (m_BuildDialogCloseRequested) {
        m_BuildDialogCloseRequested = false;
        ImGui::CloseCurrentPopup();
        m_BuildDialogVisible = false;
        ImGui::EndPopup();
        return;
    }

    const char* target = "PlayStation";
    if (m_BuildKind == BuildJobKind::PcNative)
        target = kHostPlatformName;
    else if (m_BuildKind == BuildJobKind::DiscFolder)
        target = "PlayStation disc folder";
    else if (m_BuildKind == BuildJobKind::Ps1AndRun)
        target = "PlayStation + emulator";

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float width = 536.0f;
    const float iconSize = std::round(IconSize() * 1.3f);
    const ImVec2 head = ImGui::GetCursorScreenPos();
    EditorIcon statusIcon = EditorIcon::Hammer;
    ImVec4 statusColor = UiTokens::Icon;
    if (!m_BuildInProgress) {
        statusIcon = m_LastBuildOk ? EditorIcon::CheckCircle : EditorIcon::XCircle;
        statusColor = m_LastBuildOk ? UiTokens::Success : UiTokens::Danger;
    }
    DrawEditorIcon(dl, statusIcon, ImVec2(head.x + iconSize * 0.5f, head.y + iconSize * 0.5f + 1.0f), iconSize, U32(statusColor));
    ImGui::SetCursorScreenPos(ImVec2(head.x + iconSize + 10.0f, head.y));
    ImGui::BeginGroup();
    ImGui::PushFont(EditorTheme::FontSemiBold());
    ImGui::Text(m_BuildInProgress ? "Building %s" : (m_LastBuildOk ? "Built %s" : "Build failed: %s"), target);
    ImGui::PopFont();
    ImGui::PushTextWrapPos(head.x + width);
    ImGui::TextColored(UiTokens::TextTertiary, "%s", m_BuildStage.empty() ? "Preparing build..." : m_BuildStage.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImGui::Dummy(ImVec2(width, 8));

    // Progress track.
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float h = 6.0f;
        dl->AddRectFilled(at, ImVec2(at.x + width, at.y + h), U32(UiTokens::BgTertiary), h * 0.5f);
        const float p = std::clamp(m_BuildProgress, 0.0f, 1.0f);
        const ImVec4 fill = m_BuildInProgress ? UiTokens::Brand : (m_LastBuildOk ? UiTokens::Success : UiTokens::Danger);
        if (p > 0.0f)
            dl->AddRectFilled(at, ImVec2(at.x + std::max(h, width * p), at.y + h), U32(fill), h * 0.5f);
        ImGui::Dummy(ImVec2(width, h + 4.0f));
        const double elapsed = std::max(0.0, ImGui::GetTime() - m_BuildStartedAt);
        ImGui::TextColored(UiTokens::TextTertiary, "%d%%", static_cast<int>(p * 100.0f + 0.5f));
        char time[32];
        std::snprintf(time, sizeof(time), "%.1f s", elapsed);
        ImGui::SameLine(width - ImGui::CalcTextSize(time).x + ImGui::GetStyle().WindowPadding.x);
        ImGui::TextColored(UiTokens::TextTertiary, "%s", time);
    }
    ImGui::Dummy(ImVec2(0, 6));

    // Output log.
    ImGui::PushStyleColor(ImGuiCol_ChildBg, UiTokens::Bg);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, EditorTheme::ShapeCornerMedium);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    ImGui::BeginChild("##build_output", ImVec2(width, 170.0f), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PushStyleColor(ImGuiCol_Text, UiTokens::TextSecondary);
    if (m_BuildLog.empty())
        ImGui::TextDisabled("Waiting for build output...");
    else
        ImGui::TextUnformatted(m_BuildLog.c_str());
    ImGui::PopStyleColor();
    if (m_BuildInProgress && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f)
        ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, 8));

    // Actions, right-aligned.
    const float bh = std::round(ImGui::GetFrameHeight() * 1.2f);
    const ImVec2 row = ImGui::GetCursorScreenPos();
    if (m_BuildInProgress) {
        const float w = LabelButtonWidth("Cancel Build", false) + 12.0f;
        ImGui::SetCursorScreenPos(ImVec2(row.x + width - w, row.y));
        if (PushButton("##cancel_build", EditorIcon::Count, "Cancel Build", w, false))
            CancelBuildProcess();
    } else {
        const float w = LabelButtonWidth("Close", false) + 24.0f;
        ImGui::SetCursorScreenPos(ImVec2(row.x + width - w, row.y));
        if (PushButton("##close_build", EditorIcon::Count, "Close", w, true)) {
            ImGui::CloseCurrentPopup();
            m_BuildDialogVisible = false;
        }
        if (!m_LastBuildMessage.empty()) {
            const float cw = LabelButtonWidth("Copy Log", false) + 12.0f;
            ImGui::SetCursorScreenPos(ImVec2(row.x + width - w - 8.0f - cw, row.y));
            if (PushButton("##copy_log", EditorIcon::Count, "Copy Log", cw, false))
                ImGui::SetClipboardText((m_LastBuildMessage + "\n\n" + m_BuildLog).c_str());
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + bh));
    ImGui::Dummy(ImVec2(width, 0));
    ImGui::EndPopup();
}

bool EditorBuildSettings::RunBuild(std::string& outMessage, bool revealOutput, bool showDialog) {
    return StartBuildProcess(BuildJobKind::Ps1, "--build-ps1", outMessage, revealOutput, showDialog);
}

bool EditorBuildSettings::RunPcNativeBuild(std::string& outMessage, bool revealOutput, bool showDialog) {
    return StartBuildProcess(BuildJobKind::PcNative, "--build-pc", outMessage, revealOutput, showDialog);
}

bool EditorBuildSettings::RunBuildAndRun(std::string& outMessage) {
    return StartBuildProcess(BuildJobKind::Ps1AndRun, "--build-ps1", outMessage);
}

bool EditorBuildSettings::RunInEmulator(std::string& outMessage) {
    if (m_BuildInProgress) {
        outMessage = "A build is already running.";
        return false;
    }
    std::string saveError;
    if (!SaveProject(saveError)) {
        outMessage = saveError;
        return false;
    }
    Ps1::Ps1BuildRequest request;
    request.projectPath = m_Project.path;
    request.settings = m_Project.player;
    request.engineRoot = PlayerBuild::GetRunningEngineDirectory();
    Ps1::Ps1BuildResult current;
    if (!Ps1::FindUpToDateBuild(request, current))
        return RunBuildAndRun(outMessage);
    m_LastPs1Build = current;
    const Ps1::LaunchResult run = LaunchPs1Build();
    m_LastBuildOk = run.success;
    m_LastBuildMessage = run.message;
    outMessage = run.message;
    return run.success;
}

Ps1::LaunchResult EditorBuildSettings::LaunchPs1Build() {
    Ps1::LaunchRequest launch;
    launch.prefs = m_Ps1Prefs;
    launch.psxExePath = m_LastPs1Build.psxExePath;
    launch.discCuePath = m_LastPs1Build.discCuePath;
    // The bundled Mipsync PCSX-Redux runs inside the editor's Emulator panel.
    Ps1::LaunchResult run;
    auto launchPs1 = GetEditorExtensionHooks().launchPs1;
    if (!launchPs1 || !launchPs1(launch, run))
        run = Ps1::LaunchInEmulator(launch);
    return run;
}

bool EditorBuildSettings::RunBuildDiscFolder(std::string& outMessage, bool revealOutput, bool showDialog) {
    return StartBuildProcess(BuildJobKind::DiscFolder, "--build-disc", outMessage, revealOutput, showDialog);
}

bool EditorBuildSettings::StartBuildProcess(BuildJobKind kind, const char* cliFlag,
                                            std::string& outMessage, bool revealOutput, bool showDialog) {
    if (m_BuildInProgress) {
        if (showDialog) m_BuildDialogRequested = true;
        outMessage = "A build is already running.";
        return false;
    }

    std::string saveError;
    if (!SaveProject(saveError)) {
        outMessage = saveError;
        m_LastBuildOk = false;
        m_LastBuildMessage = outMessage;
        return false;
    }

#ifdef _WIN32
    const fs::path exePath = GetExeDirectory() / "MipsyncEngine.exe";
    std::error_code ec;
    if (!fs::is_regular_file(exePath, ec)) {
        outMessage = "MipsyncEngine.exe was not found next to the running editor.";
        return false;
    }

    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    HANDLE outputRead = nullptr;
    HANDLE outputWrite = nullptr;
    if (!CreatePipe(&outputRead, &outputWrite, &security, 0)) {
        outMessage = "Could not create the build output pipe.";
        return false;
    }
    SetHandleInformation(outputRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = outputWrite;
    startup.hStdError = outputWrite;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    const std::wstring exe = exePath.wstring();
    const std::wstring flag = PathUtf8::FromString(cliFlag).wstring();
    const std::wstring project = PathUtf8::FromString(m_Project.path).wstring();
    std::wstring command = QuoteWindowsArgument(exe) + L" " + flag + L" " +
                           QuoteWindowsArgument(project);

    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                        exePath.parent_path().wstring().c_str(), &startup, &process)) {
        const DWORD error = GetLastError();
        CloseHandle(outputRead);
        CloseHandle(outputWrite);
        outMessage = "Could not start the isolated build process (Win32 error " +
                     std::to_string(error) + ").";
        return false;
    }
    CloseHandle(outputWrite);

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                     &limits, sizeof(limits)) ||
            !AssignProcessToJobObject(job, process.hProcess)) {
            CloseHandle(job);
            job = nullptr;
        }
    }
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);

    m_BuildProcessHandle = process.hProcess;
    m_BuildOutputReadHandle = outputRead;
    m_BuildJobHandle = job;
#elif defined(__APPLE__)
    int output[2];
    if (pipe(output) != 0) {
        outMessage = "Could not create the build output pipe.";
        return false;
    }
    fcntl(output[0], F_SETFL, O_NONBLOCK);
    // The build gets its own process group so Cancel also stops the compilers.
    const pid_t process = MacProcess::Spawn({GetExecutablePath().native(), cliFlag, m_Project.path},
                                            GetExeDirectory(), output[1], true);
    close(output[1]);
    if (process < 0) {
        close(output[0]);
        outMessage = "Could not start the isolated build process.";
        return false;
    }
    m_BuildProcessHandle = reinterpret_cast<void*>(static_cast<intptr_t>(process));
    m_BuildOutputReadHandle = reinterpret_cast<void*>(static_cast<intptr_t>(output[0]));
#endif
#if defined(_WIN32) || defined(__APPLE__)
    m_BuildKind = kind;
    m_BuildInProgress = true;
    m_RevealOutput = revealOutput;
    m_BuildFinished = false;
    m_BuildCancelled = false;
    m_BuildDialogRequested = showDialog;
    m_BuildDialogCloseRequested = !showDialog && m_BuildDialogVisible;
    m_BuildExitCode = 0;
    m_BuildProgress = 0.01f;
    m_BuildStartedAt = ImGui::GetTime();
    m_BuildStage = "Starting isolated build process";
    m_BuildLog.clear();
    m_BuildPendingOutput.clear();
    m_LastBuildMessage.clear();
    m_LastBuildOk = false;
    m_LastPs1Build = {};
    m_LastPcBuild = {};
    outMessage = "Build started.";
    return true;
#else
    (void)kind;
    (void)cliFlag;
    outMessage = "Background builds are not available on this platform.";
    m_LastBuildMessage = outMessage;
    m_LastBuildOk = false;
    return false;
#endif
}

void EditorBuildSettings::ConsumeBuildOutput(const char* bytes, size_t size) {
    m_BuildPendingOutput.append(bytes, size);
    size_t newline = 0;
    while ((newline = m_BuildPendingOutput.find('\n')) != std::string::npos) {
        std::string line = m_BuildPendingOutput.substr(0, newline);
        m_BuildPendingOutput.erase(0, newline + 1);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        ConsumeBuildLine(line);
    }
}

void EditorBuildSettings::ConsumeBuildLine(const std::string& line) {
    constexpr const char* progressPrefix = "MIPSYNC_PROGRESS\t";
    constexpr const char* resultPrefix = "MIPSYNC_RESULT_";
    if (line.rfind(progressPrefix, 0) == 0) {
        const size_t percentStart = std::strlen(progressPrefix);
        const size_t stageStart = line.find('\t', percentStart);
        if (stageStart != std::string::npos) {
            try {
                const int percent = std::stoi(line.substr(percentStart, stageStart - percentStart));
                m_BuildProgress = std::max(
                    m_BuildProgress, std::clamp(percent / 100.0f, 0.0f, 0.99f));
            } catch (...) {
            }
            m_BuildStage = line.substr(stageStart + 1);
        }
        return;
    }

    if (line.rfind(resultPrefix, 0) == 0) {
        const size_t separator = line.find('\t');
        if (separator == std::string::npos)
            return;
        const std::string key = line.substr(0, separator);
        const std::string value = line.substr(separator + 1);
        if (key == "MIPSYNC_RESULT_MESSAGE")
            m_LastBuildMessage = UnescapeBuildField(value);
        else if (key == "MIPSYNC_RESULT_OUTPUT") {
            m_LastPs1Build.outputDirectory = value;
            m_LastPcBuild.outputDirectory = value;
        } else if (key == "MIPSYNC_RESULT_PSX")
            m_LastPs1Build.psxExePath = value;
        else if (key == "MIPSYNC_RESULT_CUE")
            m_LastPs1Build.discCuePath = value;
        else if (key == "MIPSYNC_RESULT_DISC")
            m_LastPs1Build.discFolderPath = value;
        else if (key == "MIPSYNC_RESULT_EXE")
            m_LastPcBuild.executablePath = value;
        return;
    }

    if (!line.empty()) {
        m_BuildLog += line + '\n';
        constexpr size_t maxLogBytes = 64 * 1024;
        if (m_BuildLog.size() > maxLogBytes)
            m_BuildLog.erase(0, m_BuildLog.size() - maxLogBytes);
    }
}

void EditorBuildSettings::PollBuildProcess() {
#ifdef _WIN32
    if (!m_BuildInProgress || !m_BuildProcessHandle || !m_BuildOutputReadHandle)
        return;

    HANDLE process = static_cast<HANDLE>(m_BuildProcessHandle);
    HANDLE output = static_cast<HANDLE>(m_BuildOutputReadHandle);
    for (;;) {
        DWORD available = 0;
        if (!PeekNamedPipe(output, nullptr, 0, nullptr, &available, nullptr) || available == 0)
            break;
        char buffer[4096];
        DWORD read = 0;
        if (!ReadFile(output, buffer, std::min<DWORD>(available, sizeof(buffer)), &read, nullptr) ||
            read == 0)
            break;
        ConsumeBuildOutput(buffer, read);
    }

    DWORD exitCode = STILL_ACTIVE;
    if (GetExitCodeProcess(process, &exitCode) && exitCode != STILL_ACTIVE)
        FinishBuildProcess(exitCode);
#elif defined(__APPLE__)
    if (!m_BuildInProgress || !m_BuildProcessHandle || !m_BuildOutputReadHandle)
        return;

    const std::string bytes = ReadAvailable(static_cast<int>(reinterpret_cast<intptr_t>(m_BuildOutputReadHandle)));
    ConsumeBuildOutput(bytes.data(), bytes.size());
    int status = 0;
    if (waitpid(static_cast<pid_t>(reinterpret_cast<intptr_t>(m_BuildProcessHandle)), &status, WNOHANG) > 0)
        FinishBuildProcess(static_cast<unsigned long>(MacProcess::ExitCode(status)));
#endif
}

void EditorBuildSettings::FinishBuildProcess(unsigned long exitCode) {
#ifdef _WIN32
    // The process can exit between the last UI-frame poll and its final
    // structured result writes. Drain the pipe once more before closing it.
    if (m_BuildOutputReadHandle) {
        HANDLE output = static_cast<HANDLE>(m_BuildOutputReadHandle);
        for (;;) {
            DWORD available = 0;
            if (!PeekNamedPipe(output, nullptr, 0, nullptr, &available, nullptr) || available == 0)
                break;
            char buffer[4096];
            DWORD read = 0;
            if (!ReadFile(output, buffer, std::min<DWORD>(available, sizeof(buffer)), &read,
                          nullptr) || read == 0)
                break;
            ConsumeBuildOutput(buffer, read);
        }
    }
#elif defined(__APPLE__)
    if (m_BuildOutputReadHandle) {
        const int output = static_cast<int>(reinterpret_cast<intptr_t>(m_BuildOutputReadHandle));
        const std::string bytes = ReadAvailable(output);
        ConsumeBuildOutput(bytes.data(), bytes.size());
        close(output);
    }
#endif
    if (!m_BuildPendingOutput.empty()) {
        ConsumeBuildLine(m_BuildPendingOutput);
        m_BuildPendingOutput.clear();
    }
#ifdef _WIN32
    if (m_BuildOutputReadHandle)
        CloseHandle(static_cast<HANDLE>(m_BuildOutputReadHandle));
    if (m_BuildProcessHandle)
        CloseHandle(static_cast<HANDLE>(m_BuildProcessHandle));
    if (m_BuildJobHandle)
        CloseHandle(static_cast<HANDLE>(m_BuildJobHandle));
#endif
    m_BuildOutputReadHandle = nullptr;
    m_BuildProcessHandle = nullptr;
    m_BuildJobHandle = nullptr;
    m_BuildInProgress = false;
    m_BuildFinished = true;
    m_BuildProgress = 1.0f;
    m_BuildExitCode = exitCode;
    m_LastBuildOk = exitCode == 0 && !m_BuildCancelled;
    m_LastPs1Build.success = m_LastBuildOk;
    m_LastPcBuild.success = m_LastBuildOk;

    if (m_BuildCancelled) {
        m_BuildStage = "Build cancelled";
        m_LastBuildMessage = "Build cancelled.";
    } else if (m_LastBuildOk) {
        m_BuildStage = "Build complete";
    } else {
        m_BuildStage = "Build failed";
        if (m_LastBuildMessage.empty())
            m_LastBuildMessage = "Build process exited with code " + std::to_string(exitCode) + ".";
    }

    if (m_LastBuildOk && m_BuildKind == BuildJobKind::Ps1AndRun) {
        const Ps1::LaunchResult run = LaunchPs1Build();
        m_LastBuildOk = run.success;
        m_LastPs1Build.success = run.success;
        if (!m_LastBuildMessage.empty())
            m_LastBuildMessage += '\n';
        m_LastBuildMessage += run.message;
        m_BuildStage = run.success ? "Build complete - emulator launched"
                                   : "Build complete - emulator launch failed";
    }

    if (m_LastBuildOk && m_BuildKind != BuildJobKind::Ps1AndRun)
        if (m_RevealOutput) OpenSuccessfulBuildOutput();

    // Successful builds need no acknowledgement; errors and cancellations
    // keep the dialog open so their output remains visible.
    if (m_LastBuildOk)
        m_BuildDialogCloseRequested = true;
}

void EditorBuildSettings::CancelBuildProcess() {
#ifdef _WIN32
    if (m_BuildInProgress) {
        m_BuildCancelled = true;
        if (m_BuildJobHandle)
            TerminateJobObject(static_cast<HANDLE>(m_BuildJobHandle), ERROR_CANCELLED);
        else if (m_BuildProcessHandle)
            TerminateProcess(static_cast<HANDLE>(m_BuildProcessHandle), ERROR_CANCELLED);
        if (m_BuildProcessHandle)
            WaitForSingleObject(static_cast<HANDLE>(m_BuildProcessHandle), 500);
        FinishBuildProcess(ERROR_CANCELLED);
    }
#elif defined(__APPLE__)
    if (m_BuildInProgress) {
        m_BuildCancelled = true;
        const pid_t process = static_cast<pid_t>(reinterpret_cast<intptr_t>(m_BuildProcessHandle));
        int status = 0;
        kill(-process, SIGKILL);
        waitpid(process, &status, 0);
        FinishBuildProcess(static_cast<unsigned long>(MacProcess::ExitCode(status)));
    }
#endif
}

void EditorBuildSettings::OpenSuccessfulBuildOutput() {
    fs::path output;
    if (m_BuildKind == BuildJobKind::PcNative)
        output = PathUtf8::FromString(m_LastPcBuild.outputDirectory);
    else if (m_BuildKind == BuildJobKind::DiscFolder && !m_LastPs1Build.discFolderPath.empty())
        output = PathUtf8::FromString(m_LastPs1Build.discFolderPath);
    else if (!m_LastPs1Build.psxExePath.empty())
        output = PathUtf8::FromString(m_LastPs1Build.psxExePath).parent_path();
    else if (!m_LastPs1Build.outputDirectory.empty())
        output = PathUtf8::FromString(m_LastPs1Build.outputDirectory) / "out";
    std::error_code ec;
    if (!output.empty() && fs::is_directory(output, ec))
        RevealFolder(output);
}

bool EditorBuildSettings::CommandCloseBuildDialog(std::string& outError) {
    if (m_BuildInProgress) {
        outError = "The build is running. Use build cancel to stop it.";
        return false;
    }
    m_BuildDialogRequested = false;
    m_BuildDialogCloseRequested = m_BuildDialogVisible;
    return true;
}

void EditorBuildSettings::AutoSaveProject() {
    std::string outErr;
    if (!SaveProject(outErr)) {
        MIPSYNC_WARN("Failed to auto-save project settings: {}", outErr);
    }
}

} // namespace MipsyncEngine
