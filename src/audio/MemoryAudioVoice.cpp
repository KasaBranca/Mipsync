#include "MemoryAudioVoice.h"
#include <algorithm>
#include <limits>
#include <utility>
#ifdef __APPLE__
#include <cstring>
#endif
namespace MipsyncEngine {
#ifdef __APPLE__
// Runs on the queue's own thread; before AudioQueueStart it primes the buffers.
void MemoryAudioVoice::Feed(void* self,AudioQueueRef queue,AudioQueueBufferRef buffer) {
    auto& voice=*static_cast<MemoryAudioVoice*>(self);
    const size_t capacity=buffer->mAudioDataBytesCapacity/2;
    auto* out=static_cast<int16_t*>(buffer->mAudioData);
    size_t count=0;
    while(count<capacity) {
        if(voice.cursor==voice.pcm.size()){if(!voice.looping)break;voice.cursor=0;}
        const size_t n=std::min(capacity-count,voice.pcm.size()-voice.cursor);
        std::memcpy(out+count,voice.pcm.data()+voice.cursor,n*2);
        count+=n;voice.cursor+=n;
    }
    buffer->mAudioDataByteSize=static_cast<UInt32>(count*2);
    if(count)AudioQueueEnqueueBuffer(queue,buffer,0,nullptr);
    else AudioQueueStop(queue,false);
}
void MemoryAudioVoice::StateChanged(void* self,AudioQueueRef queue,AudioQueuePropertyID) {
    UInt32 running=0,size=sizeof(running);
    if(AudioQueueGetProperty(queue,kAudioQueueProperty_IsRunning,&running,&size)==noErr && !running)
        static_cast<MemoryAudioVoice*>(self)->finished=true;
}
#endif
MemoryAudioVoice::~MemoryAudioVoice() {
#ifdef _WIN32
    if(device){waveOutReset(device);waveOutUnprepareHeader(device,&header,sizeof(header));waveOutClose(device);}
#elif defined(__APPLE__)
    if(device)AudioQueueDispose(device,true);
#endif
}
bool MemoryAudioVoice::Play(std::vector<int16_t> samples,uint32_t rate,bool loop,uint32_t channels) {
#ifdef _WIN32
    if(device || samples.empty() || !rate || channels<1 || channels>8 || samples.size()>std::numeric_limits<DWORD>::max()/2)return false;
    pcm=std::move(samples);sampleRate=rate;channelCount=channels;
    WAVEFORMATEX f{};f.wFormatTag=WAVE_FORMAT_PCM;f.nChannels=channels;f.nSamplesPerSec=rate;f.wBitsPerSample=16;f.nBlockAlign=channels*2;f.nAvgBytesPerSec=rate*f.nBlockAlign;
    if(waveOutOpen(&device,WAVE_MAPPER,&f,0,0,CALLBACK_NULL)!=MMSYSERR_NOERROR){device=nullptr;return false;}
    header.lpData=reinterpret_cast<char*>(pcm.data());header.dwBufferLength=static_cast<DWORD>(pcm.size()*2);
    if(loop){header.dwFlags=WHDR_BEGINLOOP|WHDR_ENDLOOP;header.dwLoops=0xffffffff;}
    if(waveOutPrepareHeader(device,&header,sizeof(header))!=MMSYSERR_NOERROR)return false;
    return waveOutWrite(device,&header,sizeof(header))==MMSYSERR_NOERROR;
#elif defined(__APPLE__)
    if(device || samples.empty() || !rate || channels<1 || channels>8 || samples.size()%channels)return false;
    pcm=std::move(samples);sampleRate=rate;channelCount=channels;looping=loop;
    AudioStreamBasicDescription f{};f.mFormatID=kAudioFormatLinearPCM;f.mFormatFlags=kAudioFormatFlagIsSignedInteger|kAudioFormatFlagIsPacked;f.mSampleRate=rate;f.mChannelsPerFrame=channels;f.mBitsPerChannel=16;f.mFramesPerPacket=1;f.mBytesPerFrame=f.mBytesPerPacket=channels*2;
    if(AudioQueueNewOutput(&f,Feed,this,nullptr,nullptr,0,&device)!=noErr){device=nullptr;return false;}
    AudioQueueAddPropertyListener(device,kAudioQueueProperty_IsRunning,StateChanged,this);
    // Three 50 ms buffers; short clips simply leave the later ones unused.
    for(int i=0;i<3 && (loop || cursor<pcm.size());++i) {
        AudioQueueBufferRef buffer=nullptr;
        if(AudioQueueAllocateBuffer(device,(rate/20+1)*channels*2,&buffer)!=noErr)return false;
        Feed(this,device,buffer);
    }
    return AudioQueueStart(device,nullptr)==noErr;
#else
    return false;
#endif
}
void MemoryAudioVoice::Pause(bool value) {
    paused=value;
#ifdef _WIN32
    if(device){if(value)waveOutPause(device);else waveOutRestart(device);}
#elif defined(__APPLE__)
    if(device && !finished){if(value)AudioQueuePause(device);else AudioQueueStart(device,nullptr);}
#endif
}
void MemoryAudioVoice::SetVolume(int level) {
#ifdef _WIN32
    if(device){DWORD v=static_cast<DWORD>(std::clamp(level,0,1000))*65535/1000;waveOutSetVolume(device,v|(v<<16));}
#elif defined(__APPLE__)
    if(device)AudioQueueSetParameter(device,kAudioQueueParam_Volume,std::clamp(level,0,1000)/1000.0f);
#endif
}
bool MemoryAudioVoice::IsPlaying() const {
#ifdef _WIN32
    return device && !paused && !(header.dwFlags&WHDR_DONE);
#elif defined(__APPLE__)
    return device && !paused && !finished;
#else
    return false;
#endif
}
uint64_t MemoryAudioVoice::PositionMs() const {
#ifdef _WIN32
    if(!device || !sampleRate)return 0;
    MMTIME t{};t.wType=TIME_SAMPLES;
    if(waveOutGetPosition(device,&t,sizeof(t))!=MMSYSERR_NOERROR)return 0;
    uint64_t samples=t.wType==TIME_SAMPLES?t.u.sample:(t.wType==TIME_BYTES?t.u.cb/(2*channelCount):0);
    if(!pcm.empty())samples%=pcm.size()/channelCount;return samples*1000/sampleRate;
#elif defined(__APPLE__)
    AudioTimeStamp t{};
    if(!device || AudioQueueGetCurrentTime(device,nullptr,&t,nullptr)!=noErr || t.mSampleTime<0)return 0;
    return static_cast<uint64_t>(t.mSampleTime)%(pcm.size()/channelCount)*1000/sampleRate;
#else
    return 0;
#endif
}
}
