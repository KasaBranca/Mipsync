#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace MipsyncEngine::Mips {

struct PsxExportedTexture {
    int width = 0;
    int height = 0;
    std::vector<uint16_t> pixels565; // row-major, PSX 16-bit direct color
};

/// Load and downsample an image for PS1 VRAM (16 bpp). `maxSize` is longest edge (e.g. 128).
bool LoadPsxTextureFromFile(const std::string& absPath, int maxSize, PsxExportedTexture& out,
                            std::string& outError, bool flipVertically = true);

bool EmitTexturesDataC(const std::vector<std::string>& projectRelativePaths,
                       const std::string& projectRoot, const std::string& outCFile,
                       std::string& outError,
                       const std::vector<std::string>& backgroundPaths = {},
                       const std::vector<int>& textureMaxSizes = {},
                       const std::unordered_map<std::string, std::vector<uint8_t>>& indexedPages = {});

/// VRAM position of the shared font CLUT (free space below the framebuffers).
constexpr int kPs1FontClutX = 320;
constexpr int kPs1FontClutY = 480;
/// 4-bit CLUT TIM of a 256x256 font page (indices 0 clear, 1 opaque, 2 half).
std::vector<uint32_t> BuildFontPageTim4(int vramX, int vramY, const std::vector<uint8_t>& indices);

} // namespace MipsyncEngine::Mips
