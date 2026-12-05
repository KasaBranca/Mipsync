// SPDX-License-Identifier: GPL-2.0-or-later
#include "EmulatorBridge.h"

#include "../core/Log.h"
#include "../renderer/Texture.h"
#include "../ps1/Ps1EditorPrefs.h"
#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace MipsyncEngine {

EmulatorBridge& EmulatorBridge::Get() {
    static EmulatorBridge bridge;
    return bridge;
}

EmulatorBridge::~EmulatorBridge() {
    Stop();
}

Ps1::LaunchResult EmulatorBridge::Start(Ps1::LaunchRequest request) {
    Stop();
    Ps1::LaunchResult result;
#ifdef _WIN32
    m_ShmName = "Local\\mipsync-emu-" + std::to_string(GetCurrentProcessId());
    HANDLE mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                        EmulatorShm::TotalBytes, m_ShmName.c_str());
    if (!mapping) {
        result.message = "Cannot create the emulator shared memory.";
        return result;
    }
    m_Shm = static_cast<EmulatorShm*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, EmulatorShm::TotalBytes));
    m_MappingHandle = mapping;
#else
    // macOS limits POSIX shm names to 31 characters.
    m_ShmName = "/mipsync-emu-" + std::to_string(getpid());
    shm_unlink(m_ShmName.c_str());
    const int fd = shm_open(m_ShmName.c_str(), O_CREAT | O_RDWR, 0600);
    if (fd >= 0 && ftruncate(fd, EmulatorShm::TotalBytes) == 0) {
        void* p = mmap(nullptr, EmulatorShm::TotalBytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED)
            m_Shm = static_cast<EmulatorShm*>(p);
    }
    if (fd >= 0)
        close(fd);
#endif
    if (!m_Shm) {
        ReleaseShm();
        result.message = "Cannot create the emulator shared memory.";
        return result;
    }
    std::memset(m_Shm, 0, sizeof(EmulatorShm));
    m_Shm->magic = EmulatorShm::Magic;
    m_Shm->version = EmulatorShm::Version;

    request.bridgeShm = m_ShmName;
    result = Ps1::LaunchInEmulator(request);
    if (!result.success) {
        ReleaseShm();
        return result;
    }
    m_ProcessId = result.processId;
    m_LastFrame = 0;
    m_Statistics = {};
    m_RateTime = 0.0;
    m_LastHeartbeat = 0;
    m_LastHeartbeatTime = glfwGetTime();
    m_Started = true;
    m_Status = "Booting...";
    result.message = "Running in the Emulator panel.";
    return result;
}

void EmulatorBridge::Stop() {
    if (!m_Shm)
        return;
    SendCommand(EmulatorShm::Quit);
    // Give the emulator a moment to exit on its own, then end it.
    const uint32_t beat = m_Shm->heartbeat;
    for (int i = 0; i < 20; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (m_Shm->heartbeat == beat && i > 5)
            break;
    }
#ifdef _WIN32
    if (m_ProcessId > 0) {
        if (HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(m_ProcessId))) {
            TerminateProcess(process, 0);
            CloseHandle(process);
        }
    }
#else
    if (m_ProcessId > 0)
        kill(static_cast<pid_t>(m_ProcessId), SIGTERM);
#endif
    m_ProcessId = -1;
    ReleaseShm();
    m_Texture.reset();
    m_Width = m_Height = 0;
    m_Status = "Stopped";
}

void EmulatorBridge::ReleaseShm() {
#ifdef _WIN32
    if (m_Shm)
        UnmapViewOfFile(m_Shm);
    if (m_MappingHandle)
        CloseHandle(static_cast<HANDLE>(m_MappingHandle));
    m_MappingHandle = nullptr;
#else
    if (m_Shm)
        munmap(m_Shm, EmulatorShm::TotalBytes);
    if (!m_ShmName.empty())
        shm_unlink(m_ShmName.c_str());
#endif
    m_Shm = nullptr;
}

bool EmulatorBridge::ConsumeStarted() {
    const bool started = m_Started;
    m_Started = false;
    return started;
}

bool EmulatorBridge::Paused() const {
    return m_Shm && m_Shm->paused;
}

double EmulatorBridge::SecondsSinceHeartbeat() const {
    return m_Shm ? glfwGetTime() - m_LastHeartbeatTime : 0.0;
}

void EmulatorBridge::SetInput(const PadInput& pad1, const PadInput& pad2) {
    if (!m_Shm)
        return;
    m_Shm->pad1Pressed = pad1.pressed;
    m_Shm->pad2Pressed = pad2.pressed;
    const PadInput* pads[2] = {&pad1, &pad2};
    for (int port = 0; port < 2; ++port) {
        for (int axis = 0; axis < 4; ++axis)
            m_Shm->padSticks[port][axis] = pads[port]->sticks[axis];
        m_Shm->padAnalog[port] = pads[port]->analog ? 1 : 0;
    }
}

void EmulatorBridge::SendCommand(EmulatorShm::Command command) {
    if (!m_Shm)
        return;
    m_Shm->command = command;
    std::atomic_thread_fence(std::memory_order_release);
    m_Shm->commandSeq = m_Shm->commandSeq + 1;
}

void EmulatorBridge::UpdateStatistics() {
    // Rates over half-second windows of wall-clock time, so they show what
    // the game reaches in real time (an emulator running slow shows too).
    const double now = glfwGetTime();
    const uint32_t vsyncs = m_Shm->vsyncs, gameFrames = m_Shm->gameFrames;
    if (m_RateTime == 0.0) {
        m_RateTime = now;
        m_RateVsyncs = vsyncs;
        m_RateGameFrames = gameFrames;
    } else if (now - m_RateTime >= 0.5) {
        const double elapsed = now - m_RateTime;
        const bool paused = m_Shm->paused != 0;
        m_Statistics.refreshRate = paused ? 0.0 : (vsyncs - m_RateVsyncs) / elapsed;
        m_Statistics.gameFrameRate = paused ? 0.0 : (gameFrames - m_RateGameFrames) / elapsed;
        if (gameFrames - m_RateGameFrames > 1) m_Statistics.flips = true;
        m_RateTime = now;
        m_RateVsyncs = vsyncs;
        m_RateGameFrames = gameFrames;
    }
    m_Statistics.pal = m_Shm->isPal != 0;
    m_Statistics.width = m_Shm->displayW;
    m_Statistics.height = m_Shm->displayH;
    m_Statistics.is24Bit = m_Shm->is24Bit != 0;
    m_Statistics.triangles = m_Shm->lastTriangles;
    m_Statistics.sprites = m_Shm->lastSprites;
    m_Statistics.lines = m_Shm->lastLines;
}

void EmulatorBridge::Poll() {
    if (!m_Shm)
        return;
    if (m_Shm->heartbeat != m_LastHeartbeat) {
        m_LastHeartbeat = m_Shm->heartbeat;
        m_LastHeartbeatTime = glfwGetTime();
    }
    UpdateStatistics();
    const uint32_t frame = m_Shm->frame;
    if (frame == m_LastFrame || (frame & 1u))
        return;
    std::atomic_thread_fence(std::memory_order_acquire);
    const int x0 = m_Shm->displayX, y0 = m_Shm->displayY;
    const int w = std::clamp<int>(m_Shm->displayW, 0, 1024);
    const int h = std::clamp<int>(m_Shm->displayH, 0, 512);
    const bool is24 = m_Shm->is24Bit != 0;
    const bool enabled = m_Shm->displayEnabled != 0;
    if (w <= 0 || h <= 0)
        return;
    const auto* vram = reinterpret_cast<const uint8_t*>(m_Shm) + EmulatorShm::VramOffset;
    m_Rgba.assign(static_cast<size_t>(w) * h * 4, 0);
    for (int y = 0; y < h && enabled; ++y) {
        const int vy = (y0 + y) & 511;
        const uint8_t* row = vram + static_cast<size_t>(vy) * 2048;
        uint8_t* out = &m_Rgba[static_cast<size_t>(y) * w * 4];
        for (int x = 0; x < w; ++x) {
            if (is24) {
                const int byte = (x0 * 2 + x * 3) % 2048;
                out[x * 4 + 0] = row[byte];
                out[x * 4 + 1] = row[(byte + 1) % 2048];
                out[x * 4 + 2] = row[(byte + 2) % 2048];
            } else {
                const int vx = (x0 + x) & 1023;
                const uint16_t c = static_cast<uint16_t>(row[vx * 2] | (row[vx * 2 + 1] << 8));
                const uint8_t r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
                out[x * 4 + 0] = static_cast<uint8_t>((r << 3) | (r >> 2));
                out[x * 4 + 1] = static_cast<uint8_t>((g << 3) | (g >> 2));
                out[x * 4 + 2] = static_cast<uint8_t>((b << 3) | (b >> 2));
            }
            out[x * 4 + 3] = 255;
        }
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    if (m_Shm->frame != frame)
        return; // torn: the emulator wrote meanwhile; take the next one
    m_LastFrame = frame;

    if (!m_Texture || m_Width != w || m_Height != h) {
        TextureParams params;
        params.nearestFilter = true;
        params.clampToEdge = true;
        params.maxSize = 1024;
        params.flipVerticallyOnLoad = false;
        m_Texture = std::make_unique<Texture>(w, h, m_Rgba.data(), 4, params);
        m_Width = w;
        m_Height = h;
    } else {
        glBindTexture(GL_TEXTURE_2D, m_Texture->GetID());
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, m_Rgba.data());
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    m_Status = m_Shm->paused ? "Paused" : "Running";
}

} // namespace MipsyncEngine
