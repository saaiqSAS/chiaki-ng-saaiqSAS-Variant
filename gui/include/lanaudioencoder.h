// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

// Encodes shared browser audio away from the console's audio callback.
class LanAudioEncoder
{
public:
    using Output = std::function<void(const uint8_t *, size_t, uint32_t)>;
    explicit LanAudioEncoder(Output output);
    ~LanAudioEncoder();
    void Submit(const int16_t *pcm, size_t frames, int channels, int rate, int64_t endTick, bool enabled);
    void Reset();
    void SetBitrate(int bitrate) { targetBitrate.store(bitrate); }

private:
    void Run();
    struct Block {
        std::vector<int16_t> samples;
        int channels, rate;
        int64_t startTick;
        unsigned generation;
    };
    Output output;
    std::atomic<int> targetBitrate{40000};
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Block> queue;
    unsigned generation = 0;
    bool stopping = false, encoding = false;
    std::thread worker;
};
