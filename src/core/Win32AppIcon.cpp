#include "Win32AppIcon.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shobjidl.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#include <imgui.h>
#include <unordered_set>
#endif

namespace MipsyncEngine::Win32AppIcon {

#ifdef _WIN32

namespace {

constexpr int kIconResourceId = 1;

HICON g_BigIcon = nullptr;
HICON g_SmallIcon = nullptr;
std::unordered_set<HWND> g_IconAppliedHwnds;

HICON LoadEmbeddedIcon(int cx, int cy) {
    return static_cast<HICON>(LoadImageW(
        GetModuleHandleW(nullptr), MAKEINTRESOURCEW(kIconResourceId), IMAGE_ICON,
        cx, cy, LR_DEFAULTCOLOR));
}

void EnsureIconsLoaded() {
    if (!g_BigIcon)
        g_BigIcon = LoadEmbeddedIcon(GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON));
    if (!g_SmallIcon)
        g_SmallIcon = LoadEmbeddedIcon(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));
}

// The editor is a dark application; a white system caption above it reads as
// unfinished. Ask DWM for a dark caption matching the canvas tone. Loaded at
// runtime so no extra import library is needed; older Windows ignores it.
void ApplyDarkCaption(HWND hwnd) {
    using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    static DwmSetWindowAttributeFn setAttribute = [] {
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
        return dwm ? reinterpret_cast<DwmSetWindowAttributeFn>(
                         GetProcAddress(dwm, "DwmSetWindowAttribute"))
                   : nullptr;
    }();
    if (!setAttribute)
        return;
    constexpr DWORD kUseImmersiveDarkMode = 20; // DWMWA_USE_IMMERSIVE_DARK_MODE
    constexpr DWORD kBorderColor = 34;          // DWMWA_BORDER_COLOR (Windows 11)
    constexpr DWORD kCaptionColor = 35;         // DWMWA_CAPTION_COLOR (Windows 11)
    constexpr DWORD kTextColor = 36;            // DWMWA_TEXT_COLOR (Windows 11)
    const BOOL dark = TRUE;
    // One step darker than the editor chrome (UiTokens::Bg #1E1E1E) so the
    // system caption reads as a separate band above the menu bar.
    const COLORREF caption = RGB(0x14, 0x14, 0x14);
    const COLORREF text = RGB(0xED, 0xED, 0xED);
    setAttribute(hwnd, kUseImmersiveDarkMode, &dark, sizeof(dark));
    setAttribute(hwnd, kCaptionColor, &caption, sizeof(caption));
    setAttribute(hwnd, kBorderColor, &caption, sizeof(caption));
    setAttribute(hwnd, kTextColor, &text, sizeof(text));
}

void ApplyToHwnd(HWND hwnd) {
    if (!hwnd)
        return;
    if (!g_IconAppliedHwnds.insert(hwnd).second)
        return;

    ApplyDarkCaption(hwnd);

    EnsureIconsLoaded();
    if (g_BigIcon) {
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(g_BigIcon));
        SetClassLongPtrW(hwnd, GCLP_HICON, reinterpret_cast<LONG_PTR>(g_BigIcon));
    }
    if (g_SmallIcon) {
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(g_SmallIcon));
        SetClassLongPtrW(hwnd, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(g_SmallIcon));
    }
}

} // namespace

void SetAppUserModelId(const wchar_t* id) {
    if (!id || !id[0])
        return;
    // New ID avoids reusing a stale pinned-taskbar icon from an older build.
    SetCurrentProcessExplicitAppUserModelID(id);
}

void ApplyToGlfwWindow(GLFWwindow* window) {
    if (!window)
        return;
    ApplyToHwnd(glfwGetWin32Window(window));
}

void ApplyToImGuiViewports() {
    if (!ImGui::GetCurrentContext())
        return;

    ImGuiPlatformIO& platformIo = ImGui::GetPlatformIO();
    for (ImGuiViewport* viewport : platformIo.Viewports) {
        // PlatformHandle is the GLFWwindow*; the HWND lives in PlatformHandleRaw.
        if (!viewport || !viewport->PlatformHandleRaw)
            continue;
        ApplyToHwnd(static_cast<HWND>(viewport->PlatformHandleRaw));
    }
}

#else

void SetAppUserModelId(const wchar_t*) {}
void ApplyToGlfwWindow(GLFWwindow*) {}
void ApplyToImGuiViewports() {}

#endif

} // namespace MipsyncEngine::Win32AppIcon
