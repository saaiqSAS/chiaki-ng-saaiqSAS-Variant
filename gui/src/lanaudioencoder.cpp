// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#include "lanaudioencoder.h"
#include <opus/opus.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <utility>

LanAudioEncoder::LanAudioEncoder(Output out) : output(std::move(out)), worker([this] { Run(); }) {}
LanAudioEncoder::~LanAudioEncoder()
{
    { std::lock_guard<std::mutex> lock(mutex); stopping=true; queue.clear(); }
    wake.notify_all();
    if(worker.joinable()) worker.join();
}
void LanAudioEncoder::Reset()
{
    std::lock_guard<std::mutex> lock(mutex);
    ++generation; queue.clear(); encoding=false;
}
void LanAudioEncoder::Submit(const int16_t *pcm, size_t frames, int channels, int rate, int64_t endTick, bool enabled)
{
    std::lock_guard<std::mutex> lock(mutex);
    if(stopping) return;
    if(!enabled || !pcm || (channels!=1 && channels!=2) ||
       (rate!=8000 && rate!=12000 && rate!=16000 && rate!=24000 && rate!=48000) || !frames || frames>size_t(rate/5)) {
        if(encoding) { ++generation; queue.clear(); encoding=false; }
        return;
    }
    // Drop old audio rather than allowing a network or CPU stall to add latency.
    encoding=true;
    const int64_t start=std::max<int64_t>(0,endTick-static_cast<int64_t>(frames)*48000/rate);
    if(!queue.empty() && (queue.size()>=8 || endTick-queue.front().startTick>2880)) {
        ++generation; queue.clear(); // Bound pending sound to 60 ms regardless of block size.
    }
    queue.push_back({std::vector<int16_t>(pcm,pcm+frames*channels),channels,rate,start,generation});
    wake.notify_one();
}
void LanAudioEncoder::Run()
{
    OpusEncoder *encoder=nullptr;
    std::vector<int16_t> pending;
    unsigned current=~0u;
    int rate=0, channels=0, lastBitrate=0;
    int64_t nextTick=0;
    std::array<unsigned char,1500> packet{};
    for(;;) {
        Block block;
        {
            std::unique_lock<std::mutex> lock(mutex);
            wake.wait(lock,[this] { return stopping || !queue.empty(); });
            if(stopping) break;
            block=std::move(queue.front()); queue.pop_front();
        }
        if(current!=block.generation || rate!=block.rate || channels!=block.channels) {
            if(encoder) opus_encoder_destroy(encoder);
            rate=block.rate; channels=block.channels; current=block.generation;
            int error=OPUS_OK;
            encoder=opus_encoder_create(rate,channels,OPUS_APPLICATION_AUDIO,&error);
            pending.clear(); nextTick=block.startTick; lastBitrate=0;
            if(!encoder || error!=OPUS_OK) {
                if(encoder) opus_encoder_destroy(encoder);
                encoder=nullptr; current=~0u; continue;
            }
            opus_encoder_ctl(encoder,OPUS_SET_COMPLEXITY(4));
            opus_encoder_ctl(encoder,OPUS_SET_VBR(1));
            opus_encoder_ctl(encoder,OPUS_SET_VBR_CONSTRAINT(1));
            opus_encoder_ctl(encoder,OPUS_SET_INBAND_FEC(1));
            opus_encoder_ctl(encoder,OPUS_SET_PACKET_LOSS_PERC(5));
            opus_encoder_ctl(encoder,OPUS_SET_DTX(1));
        }
        if(!encoder) continue;
        // The receiver can deliver a few frames together. Resync only after a real gap.
        const int64_t pendingTicks=static_cast<int64_t>(pending.size()/channels)*48000/rate;
        if(std::llabs(block.startTick-(nextTick+pendingTicks))>4800) {
            pending.clear(); nextTick=block.startTick;
        }
        pending.insert(pending.end(),block.samples.begin(),block.samples.end());
        const size_t samplesPerPacket=static_cast<size_t>(rate/50)*channels;
        size_t offset=0;
        while(pending.size()-offset>=samplesPerPacket) {
            const int bitrate=targetBitrate.load();
            if(bitrate!=lastBitrate) {
                opus_encoder_ctl(encoder,OPUS_SET_BITRATE(bitrate));
                opus_encoder_ctl(encoder,OPUS_SET_FORCE_CHANNELS(bitrate<=24000 && channels==2 ? 1 : OPUS_AUTO));
                lastBitrate=bitrate;
            }
            const int bytes=opus_encode(encoder,pending.data()+offset,rate/50,packet.data(),packet.size());
            const uint32_t timestamp=static_cast<uint32_t>(nextTick);
            nextTick+=960; offset+=samplesPerPacket;
            bool valid;
            { std::lock_guard<std::mutex> lock(mutex); valid=!stopping && current==generation; }
            // DTX packets of one or two bytes carry no useful audio.
            if(valid && bytes>2) output(packet.data(),static_cast<size_t>(bytes),timestamp);
        }
        if(offset) pending.erase(pending.begin(),pending.begin()+offset);
    }
    if(encoder) opus_encoder_destroy(encoder);
}
