#pragma once
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Runs the bundled Mipsync PCSX-Redux fork headless and shows its screen in
// the editor's Emulator panel. The emulator publishes VRAM and the display
// area each frame through shared memory and reads controller input and
// commands back (see the fork's src/main/mipsyncui.h).

#include "../ps1/Ps1Runner.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace MipsyncEngine {

class Texture;

struct EmulatorShm {
    static constexpr uint32_t Magic = 0x4e595350; // "PSYN"
    static constexpr uint32_t Version = 1;
    static constexpr uint32_t VramOffset = 4096;
    static constexpr uint32_t VramBytes = 1024 * 512 * 2;
    static constexpr uint32_t TotalBytes = VramOffset + VramBytes;

    uint32_t magic;
    uint32_t version;
    volatile uint32_t frame;
    int16_t displayX, displayY, displayW, displayH;
    uint8_t is24Bit, displayEnabled, paused, reserved0;
    volatile uint32_t heartbeat;
    volatile uint16_t pad1Pressed;
    volatile uint16_t pad2Pressed;
    volatile uint32_t commandSeq;
    volatile uint32_t command;
    enum Command : uint32_t { None = 0, SoftReset = 1, HardReset = 2, Pause = 3, Resume = 4, Quit = 5 };
};

/// PS1 pad bits (set = pressed).
namespace Ps1Pad {
constexpr uint16_t Select = 1u << 0, Start = 1u << 3, Up = 1u << 4, Right = 1u << 5, Down = 1u << 6,
                   Left = 1u << 7, L2 = 1u << 8, R2 = 1u << 9, L1 = 1u << 10, R1 = 1u << 11,
                   Triangle = 1u << 12, Circle = 1u << 13, Cross = 1u << 14, Square = 1u << 15;
}

class EmulatorBridge {
public:
    static EmulatorBridge& Get();
    ~EmulatorBridge();

    /// Starts the emulator in the panel; stops any running session first.
    Ps1::LaunchResult Start(Ps1::LaunchRequest request);
    void Stop();
    bool IsRunning() const { return m_Shm != nullptr; }
    /// Set when a session starts; the editor focuses the panel once.
    bool ConsumeStarted();

    /// Uploads a new frame to the texture when one is ready. Main thread.
    void Poll();
    const Texture* GetTexture() const { return m_Texture.get(); }
    int DisplayWidth() const { return m_Width; }
    int DisplayHeight() const { return m_Height; }
    bool Paused() const;
    /// Seconds since the emulator last updated, for crash detection.
    double SecondsSinceHeartbeat() const;
    const std::string& Status() const { return m_Status; }

    void SetPad(uint16_t pad1Pressed, uint16_t pad2Pressed = 0);
    void SendCommand(EmulatorShm::Command command);

private:
    EmulatorBridge() = default;
    void ReleaseShm();

    EmulatorShm* m_Shm = nullptr;
    std::string m_ShmName;
    long long m_ProcessId = -1;
    void* m_MappingHandle = nullptr; // Windows
    uint32_t m_LastFrame = 0;
    uint32_t m_LastHeartbeat = 0;
    double m_LastHeartbeatTime = 0.0;
    bool m_Started = false;
    std::string m_Status;
    std::unique_ptr<Texture> m_Texture;
    int m_Width = 0, m_Height = 0;
    std::vector<uint8_t> m_Rgba;
};

} // namespace MipsyncEngine
