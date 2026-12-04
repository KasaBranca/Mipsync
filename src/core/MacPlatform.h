#pragma once
#ifdef __APPLE__
#include <cstddef>
#include <filesystem>
#include <string>

namespace MipsyncEngine::MacPlatform {
/// Native "open file" panel; UTF-8 path, or empty when cancelled. Choosing an
/// application bundle returns the executable inside it.
std::string OpenFileDialog();
void SetDockIcon(const std::filesystem::path& image);

struct ImeComposition {
    std::string text;
    std::size_t caretByteOffset = 0;
};

// GLFW delivers committed characters. These functions make Cocoa's marked
// text and the candidate window available to the active editor input.
void InstallImeSupport();
const ImeComposition* GetImeComposition(void* nativeWindow, unsigned int inputId);
void SetImeInput(void* nativeWindow, unsigned int inputId, float x, float y, float lineHeight);
void FinishImeFrame(unsigned int activeInputId);
} // namespace MipsyncEngine::MacPlatform
#endif
