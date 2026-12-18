// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once

#include <QByteArray>
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

// One decoder feeds both browser codecs. Each active encoder profile is encoded
// once, regardless of how many viewers subscribe to it.
class LanVideoAdaptive
{
public:
    static constexpr std::array Heights{1080, 720, 540, 360, 240, 144};
    static constexpr std::array Widths{1920, 1280, 960, 640, 426, 256};
    static constexpr std::array Rates{3500000, 1600000, 900000, 400000, 220000, 96000};
    static constexpr std::array FrameRates{20, 25, 28, 30, 35, 40, 50, 60};
    enum Quality { Low, Standard, High, Ultra, QualityCount };
    static constexpr std::array RatePercent{60, 100, 200, 300};
    static constexpr int Profiles = Heights.size() * FrameRates.size() * QualityCount;
    using LayerMask = std::bitset<2 * Profiles>;
    static constexpr int ProfileIndex(int level, int fpsIndex, int quality)
    {
        return (level * FrameRates.size() + fpsIndex) * QualityCount + quality;
    }
    static constexpr int Level(int profile) { return profile / QualityCount / FrameRates.size(); }
    static constexpr int Fps(int profile) { return FrameRates[profile / QualityCount % FrameRates.size()]; }
    static constexpr int QualityIndex(int profile) { return profile % QualityCount; }
    static constexpr int TargetRate(int profile)
    {
        const int fps = Fps(profile);
        return (Rates[Level(profile)] * RatePercent[QualityIndex(profile)] / 100) * (fps > 30 ? fps : 30) / 30;
    }
    static constexpr int Layer(bool vp8, int profile) { return vp8 * Profiles + profile; }

    struct Packet {
        QByteArray data;
        uint32_t timestamp;
        int profile;
        bool vp8, keyframe;
        int hardware;
        int processingMs;
    };
    using Output = std::function<void(const Packet &)>;
    using Event = std::function<void()>;
    using Failure = std::function<void(bool)>;
    LanVideoAdaptive(Output output, Event requestKeyframe, Failure failed);
    ~LanVideoAdaptive();
    bool CanDecode(bool hevc, bool vp8) const;
    void Submit(const uint8_t *data, size_t size, bool hevc, uint32_t timestamp);
    struct SampleInfo {
        bool video = false, idr = false;
        QByteArray vps, sps, pps, h264Profile;
    };
    static SampleInfo InspectSample(const uint8_t *data, size_t size, bool hevc);
    void Submit(const uint8_t *data, size_t size, bool hevc, uint32_t timestamp, const SampleInfo &info);
    void Reset();
    void SetTargets(const LayerMask &mask);
    void ForceKeyframe(const LayerMask &mask);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
