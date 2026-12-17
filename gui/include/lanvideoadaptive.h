// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once

#include <QByteArray>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

// Decode and re-encode off the Remote Play receive thread. A bounded queue
// prevents a slow encoder from delaying the console session.
class LanVideoAdaptive
{
public:
    using Output = std::function<void(const QByteArray &)>;
    using Event = std::function<void()>;
    LanVideoAdaptive(Output output, Event requestKeyframe, Event failed, bool vp8 = false);
    ~LanVideoAdaptive();
    bool Available() const { return available.load(); }
    bool CanDecode(bool hevc) const;
    void Submit(const uint8_t *data, size_t size, bool encode, bool hevc = false);
    void Reset();
    void SetHeight(int height) { targetHeight.store(height); }
    void ForceKeyframe() { forceKeyframe.store(true); }

private:
    void Run();
    struct Sample { QByteArray data; unsigned generation; bool hevc; };
    Output output;
    Event requestKeyframe, failed;
    std::atomic<bool> available{false};
    std::atomic<int> targetHeight{720};
    std::atomic<bool> forceKeyframe{false};
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Sample> queue;
    QByteArray vps, sps, pps;
    unsigned generation = 0;
    bool stopping = false, needKeyframe = true, encoding = false, inputHevc = false;
    const bool vp8Output;
    std::thread worker;
};
