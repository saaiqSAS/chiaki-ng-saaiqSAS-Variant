// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once

#include <QByteArray>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

// One decoder feeds both browser codecs. Each active codec/size is encoded
// once, regardless of how many viewers subscribe to it.
class LanVideoAdaptive
{
public:
    static constexpr int Levels = 5;
    static constexpr int Heights[Levels] = {720, 540, 360, 240, 144};
    static constexpr int Rates[Levels] = {1600000, 900000, 400000, 220000, 96000};
    static constexpr unsigned Mask(bool vp8, int level) { return 1u << (level + (vp8 ? Levels : 0)); }

    struct Packet {
        QByteArray data;
        uint32_t timestamp;
        int level;
        bool vp8, keyframe, hardware;
        int processingMs;
    };
    using Output = std::function<void(const Packet &)>;
    using Event = std::function<void()>;
    using Failure = std::function<void(bool)>;
    LanVideoAdaptive(Output output, Event requestKeyframe, Failure failed);
    ~LanVideoAdaptive();
    bool CanDecode(bool hevc, bool vp8) const;
    void Submit(const uint8_t *data, size_t size, bool hevc, uint32_t timestamp);
    void Reset();
    void SetTargets(unsigned mask);
    void ForceKeyframe(unsigned mask);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
