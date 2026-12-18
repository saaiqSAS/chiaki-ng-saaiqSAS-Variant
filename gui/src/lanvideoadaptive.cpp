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
#include <atomic>
#include <iterator>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace {
using Clock = std::chrono::steady_clock;
LanVideoAdaptive::SampleInfo inspect(const uint8_t *data, size_t size, bool hevc)
{
    LanVideoAdaptive::SampleInfo info;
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
            if(hevc ? type>=16 && type<=21 : type==5) info.idr=true;
            if((hevc ? type>=32 && type<=34 : type==7 || type==8) && next-pos<65536) {
                QByteArray nal(reinterpret_cast<const char *>(data+pos),static_cast<int>(next-pos));
                if(hevc && type==32) info.vps=nal;
                else if(type==(hevc ? 33u : 7u)) {
                    info.sps=nal;
                    if(!hevc && next-payload>=4)
                        info.h264Profile=QByteArray(reinterpret_cast<const char *>(data+payload+1),3);
                } else info.pps=nal;
            }
        }
        pos=next; prefix=nextPrefix;
    }
    return info;
}

using Video = LanVideoAdaptive;
using Frame = std::shared_ptr<AVFrame>;
Frame own(AVFrame *p) { return Frame(p, [](AVFrame *f) { av_frame_free(&f); }); }
struct Codec {
    AVCodecContext *ctx = nullptr;
    AVPacket *packet = av_packet_alloc();
    ~Codec() { avcodec_free_context(&ctx); av_packet_free(&packet); }
    Codec() = default;
    Codec(const Codec &) = delete;
    Codec &operator=(const Codec &) = delete;
};

struct Picture {
    Frame frame;
    unsigned generation;
    uint32_t timestamp;
    Clock::time_point arrival;
};

const AVCodec *softwareEncoder(bool vp8)
{
    if(vp8) return avcodec_find_encoder_by_name("libvpx");
    if(const auto *c=avcodec_find_encoder_by_name("libx264")) return c;
    return avcodec_find_encoder_by_name("libopenh264");
}

struct Encoder {
    Codec codec;
    SwsContext *scale = nullptr;
    Frame scaled = own(av_frame_alloc());
    int64_t sequence = 0;
    int hardware = 0;
    QByteArray headers;
    ~Encoder() { sws_freeContext(scale); }

    bool open(int width, int height, int profile, bool vp8, int hardwareType)
    {
        static constexpr const char *names[] = {nullptr, "h264_qsv", "h264_nvenc", "h264_amf"};
        const auto *type = hardwareType ? avcodec_find_encoder_by_name(names[hardwareType]) : softwareEncoder(vp8);
        if(!type || !scaled || !codec.packet) return false;
        auto *c = codec.ctx = avcodec_alloc_context3(type);
        if(!c) return false;
        hardware = hardwareType;
        c->width = width;
        c->height = height;
        c->pix_fmt = hardwareType ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
        const int fps = Video::Fps(profile);
        c->time_base = {1,fps};
        c->framerate = {fps,1};
        // Smaller streams can recover from an unrecoverable packet loss sooner.
        c->gop_size = height <= 540 ? fps : fps * 2;
        c->max_b_frames = 0;
        c->thread_count = height >= 540 ? 2 : 1;
        c->flags |= AV_CODEC_FLAG_LOW_DELAY;
        c->bit_rate = Video::TargetRate(profile);
        c->rc_max_rate = c->bit_rate;
        // A small VBV reservoir limits the keyframe bursts replicated to every viewer.
        c->rc_buffer_size = c->bit_rate / (vp8 ? 5 : 10);
        auto opt = [c](const char *k, const char *v) { av_opt_set(c->priv_data, k, v, 0); };
        if(hardwareType==1) {
            opt("async_depth","1");
            opt("preset","veryfast");
            opt("profile","baseline");
            opt("forced_idr","1");
            opt("look_ahead","0");
            opt("adaptive_i","0");
        } else if(hardwareType==2) {
            opt("preset","p1");
            opt("tune","ull");
            opt("zerolatency","1");
            opt("delay","0");
            opt("forced-idr","1");
        } else if(hardwareType==3) {
            opt("usage","ultralowlatency");
            opt("quality","speed");
        } else if(vp8) {
            opt("deadline","realtime");
            opt("cpu-used","8");
            opt("lag-in-frames","0");
            opt("auto-alt-ref","0");
        } else if(!strcmp(type->name,"libx264")) {
            opt("preset","superfast");
            opt("tune","zerolatency");
            opt("profile","baseline");
            opt("forced-idr","1");
            static constexpr std::array crf{"27", "22", "19", "16"};
            opt("crf",crf[Video::QualityIndex(profile)]);
            opt("x264-params","repeat-headers=1:annexb=1:scenecut=0");
        }
        if(avcodec_open2(c,type,nullptr)<0) return false;
        scaled->format=c->pix_fmt;
        scaled->width=width;
        scaled->height=height;
        return av_frame_get_buffer(scaled.get(),32)>=0;
    }

    bool encode(const Picture &pic, int profile, bool vp8, bool force, const Video::Output &publish)
    {
        auto *c = codec.ctx;
        auto *f = pic.frame.get();
        AVFrame *input = scaled.get();
        // The decoder's frame is shared and read-only. Only change the metadata
        // on our own reference when no scaling or format conversion is needed.
        Frame direct;
        if(f->width==c->width && f->height==c->height && f->format==c->pix_fmt) {
            direct=own(av_frame_clone(f));
            if(!direct) return false;
            input=direct.get();
        } else {
            scale=sws_getCachedContext(scale,f->width,f->height,static_cast<AVPixelFormat>(f->format),
                c->width,c->height,c->pix_fmt,SWS_FAST_BILINEAR,nullptr,nullptr,nullptr);
            if(!scale || av_frame_make_writable(input)<0 ||
               sws_scale(scale,f->data,f->linesize,0,f->height,input->data,input->linesize)<=0) return false;
        }
        input->pts=sequence++;
        input->pict_type=force ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
        if(avcodec_send_frame(c,input)<0) return false;
        int status;
        while((status=avcodec_receive_packet(c,codec.packet))>=0) {
            AVPacket *p=codec.packet;
            const bool key=(p->flags & AV_PKT_FLAG_KEY)!=0;
            QByteArray bytes(reinterpret_cast<const char *>(p->data),p->size);
            if(key && !vp8) {
                const auto info=inspect(p->data,p->size,false);
                if(!info.sps.isEmpty() && !info.pps.isEmpty()) headers=info.sps+info.pps;
                else if(!headers.isEmpty()) bytes.prepend(headers);
                else { av_packet_unref(p); return false; }
            }
            av_packet_unref(p);
            const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-pic.arrival).count();
            publish({std::move(bytes),pic.timestamp,profile,vp8,key,hardware,static_cast<int>(ms)});
        }
        return status==AVERROR(EAGAIN);
    }
};
}

struct LanVideoAdaptive::Impl {
    struct Sample {
        QByteArray data;
        unsigned generation;
        bool hevc;
        uint32_t timestamp;
        Clock::time_point arrival;
    };
    struct Lane {
        std::condition_variable wake;
        Picture latest{};
        std::thread worker;
    };
    Output output;
    Event request;
    Failure failed;
    const bool h264Decoder=avcodec_find_decoder(AV_CODEC_ID_H264)!=nullptr;
    const bool hevcDecoder=avcodec_find_decoder(AV_CODEC_ID_HEVC)!=nullptr;
    std::atomic<bool> available[2]{{false},{false}};
    LayerMask targets, force; // Guarded by mutex.
    std::mutex mutex;
    std::condition_variable wake;
    unsigned generation=0;
    bool stopping=false, needKeyframe=true, hevc=false;
    QByteArray vps,sps,pps;
    std::deque<Sample> queue;
    Lane lanes[2];
    std::thread decoder;

    Impl(Output out, Event key, Failure fail)
        : output(std::move(out)), request(std::move(key)), failed(std::move(fail))
    {
        for(int i=0;i<2;++i) {
            available[i]=softwareEncoder(i)!=nullptr;
            if(available[i]) lanes[i].worker=std::thread([this,i]{ encodeLoop(i); });
        }
        decoder=std::thread([this]{ decodeLoop(); });
    }

    ~Impl()
    {
        { std::lock_guard<std::mutex> lock(mutex); stopping=true; }
        wake.notify_one();
        for(auto &lane:lanes) lane.wake.notify_one();
        decoder.join();
        for(auto &lane:lanes) if(lane.worker.joinable()) lane.worker.join();
    }

    void invalidate()
    {
        ++generation;
        queue.clear();
        for(auto &lane:lanes) lane.latest={};
        needKeyframe=true;
    }

    void submit(const uint8_t *data, size_t size, bool isHevc, uint32_t timestamp, const SampleInfo &info)
    {
        const auto now=Clock::now();
        std::unique_lock<std::mutex> lock(mutex);
        if(stopping) return;
        if(isHevc!=hevc) {
            invalidate();
            hevc=isHevc;
            sps.clear(); pps.clear(); vps.clear();
        }
        const bool changed=(!info.sps.isEmpty() && !sps.isEmpty() && sps!=info.sps) ||
                           (!info.pps.isEmpty() && !pps.isEmpty() && pps!=info.pps) ||
                           (!info.vps.isEmpty() && !vps.isEmpty() && vps!=info.vps);
        if(!info.sps.isEmpty()) sps=info.sps;
        if(!info.pps.isEmpty()) pps=info.pps;
        if(!info.vps.isEmpty()) vps=info.vps;
        if(targets.none()) return;
        // Compressed frames depend on their predecessors. On overload restart
        // from an IDR, never discard individual reference frames.
        const bool restart=changed || queue.size()>=8 ||
            (!queue.empty() && now-queue.front().arrival>std::chrono::milliseconds(90));
        if(restart) invalidate();
        if(info.video && (!needKeyframe || (info.idr && !sps.isEmpty() && !pps.isEmpty() && (!hevc || !vps.isEmpty())))) {
            QByteArray bytes;
            if(needKeyframe) {
                if(info.sps.isEmpty() || info.pps.isEmpty() || (hevc && info.vps.isEmpty())) bytes=vps+sps+pps;
                needKeyframe=false;
            }
            bytes.append(reinterpret_cast<const char *>(data),static_cast<int>(size));
            queue.push_back({std::move(bytes),generation,hevc,timestamp,now});
            wake.notify_one();
        }
        const bool refresh=restart && needKeyframe;
        lock.unlock();
        if(refresh) request();
    }

    void decodeLoop()
    {
        Codec decoderState;
        auto *&ctx=decoderState.ctx;
        auto *packet=decoderState.packet;
        unsigned current=~0u;
        for(;;) {
            Sample sample;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock,[this]{return stopping || !queue.empty();});
                if(stopping) return;
                sample=std::move(queue.front()); queue.pop_front();
            }
            if(sample.generation!=current) {
                current=sample.generation;
                const auto codecId=sample.hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
                if(ctx && ctx->codec_id==codecId) {
                    avcodec_flush_buffers(ctx);
                } else {
                    avcodec_free_context(&ctx);
                    const auto *type=avcodec_find_decoder(codecId);
                    ctx=avcodec_alloc_context3(type);
                    if(!ctx || !packet) break;
                    ctx->thread_count=2;
                    ctx->thread_type=FF_THREAD_SLICE;
                    ctx->flags|=AV_CODEC_FLAG_LOW_DELAY;
                    if(avcodec_open2(ctx,type,nullptr)<0) break;
                }
            }
            av_packet_unref(packet);
            if(av_new_packet(packet,sample.data.size())<0) break;
            memcpy(packet->data,sample.data.constData(),sample.data.size());
            if(avcodec_send_packet(ctx,packet)<0) { request(); continue; }
            for(;;) {
                Frame frame=own(av_frame_alloc());
                if(!frame || avcodec_receive_frame(ctx,frame.get())<0) break;
                std::lock_guard<std::mutex> lock(mutex);
                if(current!=generation) continue;
                for(int i=0;i<2;++i) if(laneActive(i)) {
                    // A slow encoder can retain at most one pending picture.
                    lanes[i].latest={frame,current,sample.timestamp,sample.arrival};
                    lanes[i].wake.notify_one();
                }
            }
        }
        for(int i=0;i<2;++i) if(available[i].exchange(false)) failed(i);
    }

    bool laneActive(bool vp8) const
    {
        return (vp8 ? targets >> Profiles : targets << Profiles).any();
    }

    void encodeLoop(bool vp8)
    {
        Lane &lane=lanes[vp8];
        std::array<std::unique_ptr<Encoder>, Profiles> encoders;
        std::array<Clock::time_point, Profiles> next{};
        std::array<unsigned, Profiles> encodedGeneration;
        encodedGeneration.fill(~0u);
        unsigned current=~0u;
        const bool allowHardware=!vp8 && qgetenv("CHIAKI_LAN_ENCODER")!="software";
        for(;;) {
            Picture pic;
            LayerMask active, idrs;
            {
                std::unique_lock<std::mutex> lock(mutex);
                lane.wake.wait(lock,[&]{ return stopping || lane.latest.frame || current!=generation ||
                    (!laneActive(vp8) && std::any_of(encoders.begin(),encoders.end(),
                        [](const auto &encoder){return bool(encoder);})); });
                if(stopping) return;
                if(!laneActive(vp8))
                    for(auto &encoder:encoders) encoder.reset();
                if(current!=generation || !laneActive(vp8))
                    next.fill({});
                current=generation;
                pic=std::move(lane.latest);
                active=targets;
                idrs=force;
            }
            for(int profile=0;profile<Profiles;++profile) {
                auto &encoder=encoders[profile];
                const int layer=Layer(vp8,profile);
                if(!active.test(layer)) { encoder.reset(); next[profile]={}; continue; }
                if(!pic.frame || pic.generation!=current) continue;
                const auto period=std::chrono::microseconds(1000000 / Fps(profile));
                const auto now=pic.arrival;
                auto &deadline=next[profile];
                // Allow small arrival jitter while keeping the configured long-run FPS cap.
                if(deadline!=Clock::time_point{} && now+period/5<deadline) continue;
                if(deadline==Clock::time_point{} || now>=deadline+period) deadline=now;
                deadline+=period;
                const int level=Level(profile);
                const int height=Heights[level], width=Widths[level];
                const bool idr=idrs.test(layer) || encodedGeneration[profile]!=current;
                if(idrs.test(layer)) {
                    std::lock_guard<std::mutex> lock(mutex);
                    force.reset(layer);
                }
                int candidate=allowHardware ? 1 : 4;
                for(;;) {
                    const int hw=encoder ? encoder->hardware : (candidate<=3 ? candidate : 0);
                    if(!encoder) {
                        encoder=std::make_unique<Encoder>();
                        if(!encoder->open(width,height,profile,vp8,hw)) encoder.reset();
                    }
                    const int triedHardware=encoder ? encoder->hardware : hw;
                    if(encoder && encoder->encode(pic,profile,vp8,idr,[&](const Packet &p){
                        { std::lock_guard<std::mutex> lock(mutex);
                          if(stopping || generation!=current || !targets.test(layer)) return; }
                        output(p);
                    })) {
                        encodedGeneration[profile]=current;
                        break;
                    }
                    encoder.reset();
                    if(triedHardware) { candidate=triedHardware+1; continue; }
                    available[vp8]=false;
                    failed(vp8);
                    return;
                }
            }
        }
    }
};

LanVideoAdaptive::LanVideoAdaptive(Output out, Event key, Failure fail)
    : impl(std::make_unique<Impl>(std::move(out),std::move(key),std::move(fail))) {}
LanVideoAdaptive::~LanVideoAdaptive()=default;

bool LanVideoAdaptive::CanDecode(bool hevc, bool vp8) const
{
    return impl->available[vp8] && (hevc ? impl->hevcDecoder : impl->h264Decoder);
}
void LanVideoAdaptive::Reset()
{
    std::lock_guard<std::mutex> lock(impl->mutex);
    impl->invalidate();
    impl->sps.clear(); impl->pps.clear(); impl->vps.clear();
    impl->targets.reset(); impl->force.reset();
    for(auto &lane:impl->lanes) lane.wake.notify_one();
}
void LanVideoAdaptive::SetTargets(const LayerMask &mask)
{
    std::lock_guard<std::mutex> lock(impl->mutex);
    if(mask.none() && impl->targets.any()) impl->invalidate();
    impl->targets=mask;
    impl->force &= mask;
    for(auto &lane:impl->lanes) lane.wake.notify_one();
}
void LanVideoAdaptive::ForceKeyframe(const LayerMask &mask)
{
    std::lock_guard<std::mutex> lock(impl->mutex);
    impl->force |= mask;
}
void LanVideoAdaptive::Submit(const uint8_t *data, size_t size, bool hevc, uint32_t timestamp)
{
    if(data && size && size<=16*1024*1024)
        Submit(data, size, hevc, timestamp, InspectSample(data, size, hevc));
}

void LanVideoAdaptive::Submit(const uint8_t *data, size_t size, bool hevc, uint32_t timestamp, const SampleInfo &info)
{
    if(data && size && size<=16*1024*1024)
        impl->submit(data, size, hevc, timestamp, info);
}

LanVideoAdaptive::SampleInfo LanVideoAdaptive::InspectSample(const uint8_t *data, size_t size, bool hevc)
{
    return inspect(data, size, hevc);
}
