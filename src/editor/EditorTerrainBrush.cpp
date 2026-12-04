#include "EditorTerrainBrush.h"
#include "../scene/Scene.h"

#include <glad/glad.h>
// The bundled glad is trimmed to the symbols the renderer uses.
#ifndef GL_TEXTURE_BINDING_2D
#define GL_TEXTURE_BINDING_2D 0x8069
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <vector>

namespace MipsyncEngine::EditorTerrainBrush {
namespace {

std::array<GLuint, TerrainComponent::kBrushShapeCount> s_Thumbnails{};

GLuint CreateThumbnail(int shape) {
    if (!glad_glGenTextures) return 0;
    constexpr int kPixels = 96;
    std::vector<uint8_t> rgba(static_cast<size_t>(kPixels * kPixels * 4));
    for (int y = 0; y < kPixels; ++y) {
        for (int x = 0; x < kPixels; ++x) {
            // 2x2 supersampling keeps the hard shapes' edges smooth.
            float sum = 0.0f;
            for (int s = 0; s < 4; ++s) {
                const glm::vec2 p((x + 0.25f + 0.5f * (s & 1)) / kPixels * 2.0f - 1.0f,
                                  (y + 0.25f + 0.5f * (s >> 1)) / kPixels * 2.0f - 1.0f);
                sum += TerrainComponent::BrushFalloff(shape, p * 1.04f);
            }
            uint8_t* px = &rgba[static_cast<size_t>((y * kPixels + x) * 4)];
            px[0] = px[1] = px[2] = 255;
            px[3] = static_cast<uint8_t>(std::clamp(sum * 0.25f, 0.0f, 1.0f) * 255.0f + 0.5f);
        }
    }
    GLint previous = 0, previousAlignment = 4;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousAlignment);
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kPixels, kPixels, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, previousAlignment);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
    return texture;
}

bool ToScreen(const glm::mat4& mvp, const glm::vec3& p, ImVec2 imageMin, ImVec2 imageSize, ImVec2& out, float& depth) {
    const glm::vec4 clip = mvp * glm::vec4(p, 1.0f);
    if (clip.w <= 1e-4f) return false;
    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    out = ImVec2(imageMin.x + (ndc.x * 0.5f + 0.5f) * imageSize.x, imageMin.y + (0.5f - ndc.y * 0.5f) * imageSize.y);
    depth = clip.w;
    return true;
}

} // namespace

ImTextureID Thumbnail(int shape) {
    shape = std::clamp(shape, 0, TerrainComponent::kBrushShapeCount - 1);
    GLuint& texture = s_Thumbnails[static_cast<size_t>(shape)];
    if (!texture) texture = CreateThumbnail(shape);
    return static_cast<ImTextureID>(static_cast<intptr_t>(texture));
}

void ReleaseTextures() {
    for (GLuint& texture : s_Thumbnails) {
        if (texture) glDeleteTextures(1, &texture);
        texture = 0;
    }
}

bool Pick(const TerrainComponent& terrain, const glm::mat4& world, const glm::mat4& viewProjection,
          ImVec2 mouse, ImVec2 imageMin, ImVec2 imageSize, glm::vec3& localHit) {
    if (imageSize.x <= 0.0f || imageSize.y <= 0.0f) return false;
    const float ndcX = (mouse.x - imageMin.x) / imageSize.x * 2.0f - 1.0f;
    const float ndcY = 1.0f - (mouse.y - imageMin.y) / imageSize.y * 2.0f;
    const glm::mat4 toLocal = glm::inverse(viewProjection * world);
    glm::vec4 nearPoint = toLocal * glm::vec4(ndcX, ndcY, -1.0f, 1.0f);
    glm::vec4 farPoint = toLocal * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
    if (std::abs(nearPoint.w) < 1e-8f || std::abs(farPoint.w) < 1e-8f) return false;
    const glm::vec3 origin = glm::vec3(nearPoint) / nearPoint.w;
    const glm::vec3 direction = glm::vec3(farPoint) / farPoint.w - origin;

    const float half = terrain.size * 0.5f;
    float minHeight = 0.0f, maxHeight = 0.0f;
    for (float h : terrain.heights) {
        minHeight = std::min(minHeight, h);
        maxHeight = std::max(maxHeight, h);
    }
    // Clip the ray to the heightfield's bounding box, then march it.
    float t0 = 0.0f, t1 = 1.0f;
    const glm::vec3 boxMin(-half, minHeight - 1e-3f, -half), boxMax(half, maxHeight + 1e-3f, half);
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(direction[axis]) < 1e-9f) {
            if (origin[axis] < boxMin[axis] || origin[axis] > boxMax[axis]) { t1 = -1.0f; break; }
            continue;
        }
        float a = (boxMin[axis] - origin[axis]) / direction[axis];
        float b = (boxMax[axis] - origin[axis]) / direction[axis];
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
    }
    if (t0 <= t1) {
        const float cell = terrain.size / static_cast<float>(std::max(1, terrain.subdivisions));
        const float length = glm::length(direction) * (t1 - t0);
        const int steps = std::clamp(static_cast<int>(length / (cell * 0.35f)) + 1, 2, 4096);
        auto above = [&](float t) {
            const glm::vec3 p = origin + direction * t;
            return p.y - terrain.SampleHeight(p.x, p.z);
        };
        float previousT = t0, previous = above(t0);
        for (int i = 1; i <= steps; ++i) {
            const float t = t0 + (t1 - t0) * static_cast<float>(i) / static_cast<float>(steps);
            const float value = above(t);
            if (previous >= 0.0f && value < 0.0f) {
                float lo = previousT, hi = t;
                for (int k = 0; k < 16; ++k) {
                    const float mid = (lo + hi) * 0.5f;
                    (above(mid) >= 0.0f ? lo : hi) = mid;
                }
                localHit = origin + direction * hi;
                return true;
            }
            previousT = t;
            previous = value;
        }
    }
    // Missed the surface: use the base plane so the brush still reaches the edges.
    if (std::abs(direction.y) < 1e-9f) return false;
    const float t = -origin.y / direction.y;
    if (t < 0.0f) return false;
    localHit = origin + direction * t;
    const float reach = half + terrain.brushRadius;
    if (std::abs(localHit.x) > reach || std::abs(localHit.z) > reach) return false;
    localHit.y = terrain.SampleHeight(localHit.x, localHit.z);
    return true;
}

void DrawPreview(ImDrawList* draw, const TerrainComponent& terrain, const glm::mat4& world,
                 const glm::mat4& viewProjection, ImVec2 imageMin, ImVec2 imageSize,
                 const glm::vec3& center, bool lowering) {
    const float radius = std::max(0.05f, terrain.brushRadius);
    const bool sculpt = terrain.brushMode == TerrainComponent::BrushMode::Raise ||
                        terrain.brushMode == TerrainComponent::BrushMode::Lower;
    const bool sinks = lowering || terrain.brushMode == TerrainComponent::BrushMode::Lower;
    // A stamp height that reads at any brush size without hiding the terrain.
    const float lift = sculpt ? radius * 0.32f * (sinks ? -1.0f : 1.0f) : 0.0f;
    const float drape = radius * 0.015f + 0.01f;
    const float half = terrain.size * 0.5f;
    const glm::mat4 mvp = viewProjection * world;

    const bool paint = terrain.brushMode == TerrainComponent::BrushMode::Paint;
    const glm::vec3 base = paint && lowering ? glm::vec3(0.95f)  // Shift erases paint
        : paint ? glm::vec3(0.55f, 0.85f, 0.6f)
        : glm::vec3(0.45f, 0.58f, 1.0f);
    if (paint) {
        // Paint switches whole cells: highlight exactly the cells a click would change.
        const int sub = std::max(1, terrain.subdivisions);
        const float step = terrain.size / static_cast<float>(sub);
        const float threshold = 1.0f - 0.9f * std::clamp(terrain.brushStrength / 10.0f, 0.0f, 1.0f);
        const ImU32 fill = lowering ? IM_COL32(240, 240, 240, 90) : IM_COL32(120, 220, 140, 95);
        const int x0 = std::max(0, static_cast<int>(std::floor((center.x - radius + half) / step)));
        const int x1 = std::min(sub - 1, static_cast<int>(std::floor((center.x + radius + half) / step)));
        const int z0 = std::max(0, static_cast<int>(std::floor((center.z - radius + half) / step)));
        const int z1 = std::min(sub - 1, static_cast<int>(std::floor((center.z + radius + half) / step)));
        for (int z = z0; z <= z1; ++z) {
            for (int x = x0; x <= x1; ++x) {
                const float cx = -half + (x + 0.5f) * step, cz = -half + (z + 0.5f) * step;
                if (TerrainComponent::BrushFalloff(terrain.brushShape, glm::vec2(cx - center.x, cz - center.z) / radius) <= threshold)
                    continue;
                ImVec2 q[4];
                bool ok = true;
                const float corners[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
                for (int k = 0; k < 4 && ok; ++k) {
                    const float px = -half + (x + corners[k][0]) * step, pz = -half + (z + corners[k][1]) * step;
                    float depth;
                    ok = ToScreen(mvp, glm::vec3(px, terrain.SampleHeight(px, pz) + drape, pz), imageMin, imageSize, q[k], depth);
                }
                if (ok)
                    draw->AddQuadFilled(q[0], q[1], q[2], q[3], fill);
            }
        }
    } else {
        constexpr int kGrid = 40;
        struct Sample { glm::vec3 p; float w; ImVec2 s; float depth; bool ok; };
        std::vector<Sample> samples(static_cast<size_t>((kGrid + 1) * (kGrid + 1)));
        for (int j = 0; j <= kGrid; ++j) {
            for (int i = 0; i <= kGrid; ++i) {
                const glm::vec2 u(i * 2.0f / kGrid - 1.0f, j * 2.0f / kGrid - 1.0f);
                Sample& s = samples[static_cast<size_t>(j * (kGrid + 1) + i)];
                const float x = std::clamp(center.x + u.x * radius, -half, half);
                const float z = std::clamp(center.z + u.y * radius, -half, half);
                s.w = TerrainComponent::BrushFalloff(terrain.brushShape, u);
                s.p = glm::vec3(x, terrain.SampleHeight(x, z) + drape + lift * s.w, z);
                s.ok = ToScreen(mvp, s.p, imageMin, imageSize, s.s, s.depth);
            }
        }

        // Quads that carry any influence, farthest first so the blend reads correctly.
        struct Quad { int index; float depth; };
        std::vector<Quad> quads;
        quads.reserve(kGrid * kGrid);
        for (int j = 0; j < kGrid; ++j) {
            for (int i = 0; i < kGrid; ++i) {
                const int a = j * (kGrid + 1) + i;
                const Sample* c[4] = { &samples[a], &samples[a + 1], &samples[a + kGrid + 2], &samples[a + kGrid + 1] };
                if (!(c[0]->ok && c[1]->ok && c[2]->ok && c[3]->ok)) continue;
                if (c[0]->w + c[1]->w + c[2]->w + c[3]->w <= 0.004f) continue;
                quads.push_back({ a, c[0]->depth + c[1]->depth + c[2]->depth + c[3]->depth });
            }
        }
        std::sort(quads.begin(), quads.end(), [](const Quad& x, const Quad& y) { return x.depth > y.depth; });

        const glm::vec3 light = glm::normalize(glm::vec3(-0.35f, 1.0f, 0.45f));
        const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
        auto color = [&](const Sample& s, const glm::vec3& normal) {
            const float shade = 0.55f + 0.45f * std::max(0.0f, glm::dot(normal, light));
            const glm::vec3 c = base * shade;
            const float alpha = std::clamp(0.12f + 0.55f * s.w, 0.0f, 0.7f) * (s.w > 0.0f ? 1.0f : 0.4f);
            return IM_COL32(static_cast<int>(c.r * 255), static_cast<int>(c.g * 255), static_cast<int>(c.b * 255),
                            static_cast<int>(alpha * 255));
        };
        for (const Quad& q : quads) {
            const int a = q.index;
            const int idx[4] = { a, a + 1, a + kGrid + 2, a + kGrid + 1 };
            const glm::vec3 normal = glm::normalize(glm::cross(samples[idx[3]].p - samples[idx[0]].p,
                                                              samples[idx[1]].p - samples[idx[0]].p));
            const glm::vec3 n = glm::length(normal) > 0.0f ? (normal.y < 0.0f ? -normal : normal) : glm::vec3(0, 1, 0);
            draw->PrimReserve(6, 4);
            const ImDrawIdx first = static_cast<ImDrawIdx>(draw->_VtxCurrentIdx);
            for (int k = 0; k < 4; ++k) draw->PrimWriteVtx(samples[idx[k]].s, uv, color(samples[idx[k]], n));
            draw->PrimWriteIdx(first); draw->PrimWriteIdx(first + 1); draw->PrimWriteIdx(first + 2);
            draw->PrimWriteIdx(first); draw->PrimWriteIdx(first + 2); draw->PrimWriteIdx(first + 3);
        }

    }

    // Brush bounds drawn on the surface, and the centre.
    constexpr int kRing = 64;
    std::vector<ImVec2> ring;
    ring.reserve(kRing);
    for (int k = 0; k < kRing; ++k) {
        const float angle = 6.2831853f * k / kRing;
        const float x = std::clamp(center.x + std::cos(angle) * radius, -half, half);
        const float z = std::clamp(center.z + std::sin(angle) * radius, -half, half);
        ImVec2 s; float depth;
        if (ToScreen(mvp, glm::vec3(x, terrain.SampleHeight(x, z) + drape, z), imageMin, imageSize, s, depth))
            ring.push_back(s);
    }
    const ImU32 outline = IM_COL32(static_cast<int>(base.r * 255), static_cast<int>(base.g * 255),
                                   static_cast<int>(base.b * 255), 200);
    if (ring.size() == kRing) draw->AddPolyline(ring.data(), kRing, outline, ImDrawFlags_Closed, 1.5f);
    ImVec2 c; float depth;
    if (ToScreen(mvp, glm::vec3(center.x, terrain.SampleHeight(center.x, center.z) + drape, center.z), imageMin, imageSize, c, depth))
        draw->AddCircleFilled(c, 2.5f, outline);
}

} // namespace MipsyncEngine::EditorTerrainBrush
