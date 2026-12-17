// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#include "lanvideoadaptive.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}
#include <algorithm>
#include <chrono>
#include <cstring>

namespace {
using Clock = std::chrono::steady_clock;
struct NalInfo { bool video=false, idr=false; QByteArray vps, sps, pps; };

NalInfo inspect(const uint8_t *data, size_t size, bool hevc)
{
    NalInfo info;
    auto startAt=[&](size_t from, size_t &prefix) {
        for(size_t i=from; i+2<size; ++i) {
            if(data[i] || data[i+1]) continue;
            if(data[i+2]==1) { prefix=3; return i; }
            if(i+3<size && data[i+2]==0 && data[i+3]==1) { prefix=4; return i; }
        }
        prefix=0; return size;
    };
    size_t prefix=0, pos=startAt(0,prefix);
    while(pos<size) {
        size_t payload=pos+prefix, nextPrefix=0, next=startAt(payload+1,nextPrefix);
        if(payload<next) {
            unsigned type=hevc ? (data[payload]>>1)&63 : data[payload]&31;
            if(hevc ? type<=31 : type>=1 && type<=5) info.video=true;
            if(hevc ? type>=19 && type<=21 : type==5) info.idr=true;
            if((hevc ? type>=32 && type<=34 : type==7 || type==8) && next-pos<65536) {
                QByteArray nal(reinterpret_cast<const char *>(data+pos),static_cast<int>(next-pos));
                if(hevc && type==32) info.vps=nal;
                else if(type==(hevc ? 33u : 7u)) info.sps=nal; else info.pps=nal;
            }
        }
        pos=next; prefix=nextPrefix;
    }
    return info;
}

struct CodecState {
    AVCodecContext *decoder=nullptr, *encoder=nullptr;
    AVFrame *decoded=av_frame_alloc(), *scaled=av_frame_alloc();
    AVPacket *packet=av_packet_alloc(), *encoded=av_packet_alloc();
    SwsContext *scale=nullptr;
    Clock::time_point next{};
    int64_t frameNumber=0;
    int height=0;
    ~CodecState() { clear(); av_frame_free(&decoded); av_frame_free(&scaled);
        av_packet_free(&packet); av_packet_free(&encoded); }
    void clear() {
        avcodec_free_context(&decoder); avcodec_free_context(&encoder);
        sws_freeContext(scale); scale=nullptr; height=0; frameNumber=0; next={};
        if(decoded) av_frame_unref(decoded); if(scaled) av_frame_unref(scaled);
        if(packet) av_packet_unref(packet); if(encoded) av_packet_unref(encoded);
    }
    void clearEncoder() {
        avcodec_free_context(&encoder); av_frame_unref(scaled);
        sws_freeContext(scale); scale=nullptr; height=0; frameNumber=0;
    }
};

const AVCodec *h264Encoder()
{
    if(const auto *c=avcodec_find_encoder_by_name("libx264")) return c;
    return avcodec_find_encoder_by_name("libopenh264");
}
const AVCodec *videoEncoder(bool vp8)
{
    return vp8 ? avcodec_find_encoder_by_name("libvpx") : h264Encoder();
}
}

LanVideoAdaptive::LanVideoAdaptive(Output out, Event key, Event fail, bool vp8)
    : output(std::move(out)), requestKeyframe(std::move(key)), failed(std::move(fail)), vp8Output(vp8)
{
    available.store(avcodec_find_decoder(AV_CODEC_ID_H264) && videoEncoder(vp8Output));
    if(available.load()) worker=std::thread([this]{ Run(); });
}

bool LanVideoAdaptive::CanDecode(bool hevc) const
{
    return Available() && avcodec_find_decoder(hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264);
}

LanVideoAdaptive::~LanVideoAdaptive()
{
    { std::lock_guard<std::mutex> lock(mutex); stopping=true; queue.clear(); }
    wake.notify_all();
    if(worker.joinable()) worker.join();
}

void LanVideoAdaptive::Reset()
{
    std::lock_guard<std::mutex> lock(mutex);
    ++generation; queue.clear(); vps.clear(); sps.clear(); pps.clear(); needKeyframe=true; encoding=false;
}

void LanVideoAdaptive::Submit(const uint8_t *data, size_t size, bool encode, bool hevc)
{
    if(!available.load() || !data || !size || size>16*1024*1024) return;
    const NalInfo info=inspect(data,size,hevc);
    bool request=false;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if(stopping) return;
        if(inputHevc!=hevc) {
            ++generation; queue.clear(); vps.clear(); sps.clear(); pps.clear();
            needKeyframe=true; encoding=false; inputHevc=hevc;
        }
        const bool changed=(!info.vps.isEmpty() && !vps.isEmpty() && info.vps!=vps) ||
                           (!info.sps.isEmpty() && !sps.isEmpty() && info.sps!=sps) ||
                           (!info.pps.isEmpty() && !pps.isEmpty() && info.pps!=pps);
        if(!info.vps.isEmpty()) vps=info.vps;
        if(!info.sps.isEmpty()) sps=info.sps;
        if(!info.pps.isEmpty()) pps=info.pps;
        if(!encode) {
            if(encoding) { ++generation; queue.clear(); needKeyframe=true; encoding=false; }
            return;
        }
        if(changed && encoding) {
            ++generation; queue.clear(); needKeyframe=true; request=true;
        }
        encoding=true;
        if(info.video) {
            if(queue.size()>=12) {
                ++generation; queue.clear(); needKeyframe=true; request=true;
            }
            if(!needKeyframe || (info.idr && !sps.isEmpty() && !pps.isEmpty() && (!hevc || !vps.isEmpty()))) {
                QByteArray sample;
                if(needKeyframe) { sample=vps+sps+pps; needKeyframe=false; }
                sample.append(reinterpret_cast<const char *>(data),static_cast<int>(size));
                queue.push_back({std::move(sample),generation,hevc});
                wake.notify_one();
            }
        }
    }
    if(request) requestKeyframe();
}

void LanVideoAdaptive::Run()
{
    CodecState c;
    unsigned current=~0u;
    auto fail=[this] {
        available.store(false);
        failed();
    };
    if(!c.decoded || !c.scaled || !c.packet || !c.encoded) { fail(); return; }
    for(;;) {
        Sample sample;
        {
            std::unique_lock<std::mutex> lock(mutex);
            wake.wait(lock,[this]{return stopping || !queue.empty();});
            if(stopping) return;
            sample=std::move(queue.front()); queue.pop_front();
        }
        if(current!=sample.generation) {
            c.clear(); current=sample.generation;
            c.decoder=avcodec_alloc_context3(avcodec_find_decoder(sample.hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264));
            if(!c.decoder) { fail(); return; }
            c.decoder->thread_count=2;
            c.decoder->flags|=AV_CODEC_FLAG_LOW_DELAY;
            if(avcodec_open2(c.decoder,nullptr,nullptr)<0) { fail(); return; }
        }
        av_packet_unref(c.packet);
        if(av_new_packet(c.packet,sample.data.size())<0) { fail(); return; }
        memcpy(c.packet->data,sample.data.constData(),sample.data.size());
        if(avcodec_send_packet(c.decoder,c.packet)<0) continue;
        while(avcodec_receive_frame(c.decoder,c.decoded)>=0) {
            const auto now=Clock::now();
            if(c.next!=Clock::time_point{} && now+std::chrono::milliseconds(8)<c.next) {
                av_frame_unref(c.decoded); continue;
            }
            if(c.next==Clock::time_point{} || now>c.next+std::chrono::milliseconds(100)) c.next=now;
            c.next+=std::chrono::microseconds(33333);
            const int sourceHeight=c.decoded->height, sourceWidth=c.decoded->width;
            if(sourceHeight<2 || sourceWidth<2) { av_frame_unref(c.decoded); continue; }
            const int h=std::min({sourceHeight,targetHeight.load(),720})&~1;
            const int w=std::max(2,static_cast<int>(static_cast<int64_t>(sourceWidth)*h/sourceHeight)&~1);
            if(!c.encoder || c.height!=h || c.encoder->width!=w) {
                c.clearEncoder();
                const AVCodec *codec=videoEncoder(vp8Output);
                c.encoder=avcodec_alloc_context3(codec);
                if(!c.encoder) { fail(); return; }
                c.encoder->width=w; c.encoder->height=h; c.encoder->pix_fmt=AV_PIX_FMT_YUV420P;
                c.encoder->time_base={1,30}; c.encoder->framerate={30,1};
                c.encoder->gop_size=30; c.encoder->max_b_frames=0; c.encoder->thread_count=2;
                c.encoder->bit_rate=h>=720 ? 1800000 : h>=540 ? 950000 : h>=360 ? 480000 : h>=240 ? 220000 : 96000;
                c.encoder->rc_max_rate=c.encoder->bit_rate;
                c.encoder->rc_buffer_size=c.encoder->bit_rate/2;
                if(vp8Output) {
                    av_opt_set(c.encoder->priv_data,"deadline","realtime",0);
                    av_opt_set(c.encoder->priv_data,"cpu-used","8",0);
                    av_opt_set(c.encoder->priv_data,"lag-in-frames","0",0);
                    av_opt_set(c.encoder->priv_data,"auto-alt-ref","0",0);
                } else if(!strcmp(codec->name,"libx264")) {
                    av_opt_set(c.encoder->priv_data,"preset","veryfast",0);
                    av_opt_set(c.encoder->priv_data,"tune","zerolatency",0);
                    av_opt_set(c.encoder->priv_data,"profile","baseline",0);
                    av_opt_set(c.encoder->priv_data,"level","3.1",0);
                    av_opt_set(c.encoder->priv_data,"forced-idr","1",0);
                    av_opt_set(c.encoder->priv_data,"x264-params","repeat-headers=1:annexb=1:scenecut=0",0);
                }
                if(avcodec_open2(c.encoder,codec,nullptr)<0) { fail(); return; }
                c.scaled->format=AV_PIX_FMT_YUV420P; c.scaled->width=w; c.scaled->height=h;
                if(av_frame_get_buffer(c.scaled,32)<0) { fail(); return; }
                c.height=h;
            }
            c.scale=sws_getCachedContext(c.scale,sourceWidth,sourceHeight,static_cast<AVPixelFormat>(c.decoded->format),
                w,h,AV_PIX_FMT_YUV420P,SWS_FAST_BILINEAR,nullptr,nullptr,nullptr);
            if(!c.scale || av_frame_make_writable(c.scaled)<0) { fail(); return; }
            sws_scale(c.scale,c.decoded->data,c.decoded->linesize,0,sourceHeight,c.scaled->data,c.scaled->linesize);
            c.scaled->pts=c.frameNumber++;
            c.scaled->pict_type=forceKeyframe.exchange(false) ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
            av_frame_unref(c.decoded);
            if(avcodec_send_frame(c.encoder,c.scaled)<0) { fail(); return; }
            while(avcodec_receive_packet(c.encoder,c.encoded)>=0) {
                QByteArray packet(reinterpret_cast<const char *>(c.encoded->data),c.encoded->size);
                av_packet_unref(c.encoded);
                bool valid;
                { std::lock_guard<std::mutex> lock(mutex); valid=!stopping && current==generation; }
                if(valid) output(packet);
            }
        }
    }
}
