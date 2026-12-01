#pragma once
#include <cstdint>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#elif defined(__APPLE__)
#include <AudioToolbox/AudioToolbox.h>
#include <atomic>
#endif
namespace MipsyncEngine {
// Owns a PCM buffer and its asynchronous device submission. No audio cache
// file is created when a protected player package is running.
class MemoryAudioVoice {
public:
    ~MemoryAudioVoice();
    bool Play(std::vector<int16_t> samples,uint32_t rate,bool loop,uint32_t channels=1);
    void Pause(bool paused);
    void SetVolume(int level);
    bool IsPlaying() const;
    uint64_t PositionMs() const;
private:
    std::vector<int16_t> pcm;
    uint32_t sampleRate=0;
    uint32_t channelCount=1;
    bool paused=false;
#ifdef _WIN32
    HWAVEOUT device=nullptr;
    WAVEHDR header{};
#elif defined(__APPLE__)
    static void Feed(void* self,AudioQueueRef queue,AudioQueueBufferRef buffer);
    static void StateChanged(void* self,AudioQueueRef queue,AudioQueuePropertyID property);
    AudioQueueRef device=nullptr;
    size_t cursor=0;
    bool looping=false;
    std::atomic<bool> finished{false};
#endif
};
}
