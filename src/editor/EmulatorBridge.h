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
    static constexpr uint32_t Version = 3;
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
    // Version 2: non-zero plugs a DualShock into the port; sticks are left X,
    // left Y, right X, right Y (0..255, 128 = centre, right/down higher).
    volatile uint8_t padAnalog[2];
    volatile uint8_t padSticks[2][4];
    uint8_t reserved1[2];
    // Version 3, emulator -> host statistics: emulated vertical blanks, display
    // flips (frames the game finished) and the GPU primitives received between
    // the two latest flips (quads count as two triangles).
    volatile uint32_t vsyncs;
    volatile uint32_t gameFrames;
    volatile uint32_t lastTriangles;
    volatile uint32_t lastSprites;
    volatile uint32_t lastLines;
    volatile uint8_t isPal, reserved2[3];
    enum Command : uint32_t { None = 0, SoftReset = 1, HardReset = 2, Pause = 3, Resume = 4, Quit = 5 };
};

/// PS1 pad bits (set = pressed).
namespace Ps1Pad {
constexpr uint16_t Select = 1u << 0, L3 = 1u << 1, R3 = 1u << 2, Start = 1u << 3, Up = 1u << 4, Right = 1u << 5, Down = 1u << 6,
                   Left = 1u << 7, L2 = 1u << 8, R2 = 1u << 9, L1 = 1u << 10, R1 = 1u << 11,
                   Triangle = 1u << 12, Circle = 1u << 13, Cross = 1u << 14, Square = 1u << 15;
}

/// What the Emulator's Statistics box shows.
struct EmulatorStatistics {
    double gameFrameRate = 0.0;   // display flips per second; 0 until one is seen
    double refreshRate = 0.0;     // emulated vertical blanks per second
    bool pal = false;
    int width = 0, height = 0;
    bool is24Bit = false;
    uint32_t triangles = 0, sprites = 0, lines = 0; // GPU primitives in the last game frame
    bool flips = false;           // the game double-buffers (frame rate is known)
};

/// One port's input for the emulator.
struct EmulatorPadInput {
    uint16_t pressed = 0; // Ps1Pad bits
    bool analog = false;  // a DualShock with these sticks
    uint8_t sticks[4] = {128, 128, 128, 128}; // left X, left Y, right X, right Y
};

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
    const EmulatorStatistics& Statistics() const { return m_Statistics; }

    using PadInput = EmulatorPadInput;
    void SetInput(const PadInput& pad1, const PadInput& pad2);
    void SetInput(const PadInput& pad1) { SetInput(pad1, PadInput{}); }
    void SendCommand(EmulatorShm::Command command);

private:
    EmulatorBridge() = default;
    void ReleaseShm();
    void UpdateStatistics();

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
    EmulatorStatistics m_Statistics;
    double m_RateTime = 0.0;
    uint32_t m_RateVsyncs = 0, m_RateGameFrames = 0;
};

} // namespace MipsyncEngine
