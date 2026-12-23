// SPDX-License-Identifier: MIT
// 独立于视频 v1 的音频通道。两个仓库同步维护，布局变更需升级映射名称。
#pragma once
#include "fmc_obs_protocol.h"
#include <cstring>

namespace fmc_obs {
inline constexpr wchar_t kAudioMapping[] = L"Local\\FluxMeshCast.ObsAudio.v1";

// 单写多读。48 kHz 交错立体声，最多保留约 170 ms。
struct AudioBlock {
    static constexpr unsigned capacity = 8192;
    volatile LONG64 producerTickMs;
    volatile LONG64 consumerTickMs;
    volatile LONG sequence;
    volatile LONG generation;
    volatile LONG64 frames;
    float samples[capacity * 2];

    void publish(const float *data, unsigned count)
    {
        if (!count || !isRecent(readShared(consumerTickMs), kConsumerTimeoutMs))
            return;
        if (count > capacity) {
            data += (count - capacity) * 2;
            count = capacity;
        }
        InterlockedIncrement(&sequence);
        const auto offset = static_cast<unsigned>(frames) % capacity;
        const auto first = count < capacity - offset ? count : capacity - offset;
        std::memcpy(samples + offset * 2, data, first * 2 * sizeof(float));
        std::memcpy(samples, data + first * 2, (count - first) * 2 * sizeof(float));
        InterlockedExchangeAdd64(&frames, count);
        InterlockedIncrement(&sequence);
    }
};
static_assert(offsetof(AudioBlock, samples) == 32);

class AudioReader {
public:
    AudioReader() = default;
    AudioReader(const AudioReader &) = delete;
    AudioReader &operator=(const AudioReader &) = delete;
    ~AudioReader() { reset(); }

    void reset()
    {
        if (block_) {
            if (generation_ == block_->generation) {
                retireConsumer(block_->consumerTickMs, lastBeat_);
            }
            UnmapViewOfFile(block_);
        }
        lastBeat_ = 0;
        block_ = nullptr;
    }

    bool available()
    {
        if (!block_) {
            HANDLE mapping = OpenFileMappingW(FILE_MAP_WRITE, FALSE, kAudioMapping);
            if (!mapping) return false;
            block_ = static_cast<AudioBlock *>(
                MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(AudioBlock)));
            CloseHandle(mapping);
            if (!block_) return false;
            generation_ = block_->generation;
            cursor_ = readShared(block_->frames);
        }
        if (generation_ != block_->generation ||
            !isRecent(readShared(block_->producerTickMs), kProducerTimeoutMs)) {
            reset();
            return false;
        }
        return true;
    }

    // 从接入时刻开始读取，写入冲突时等下一轮，避免阻塞 OBS 音频线程。
    unsigned read(float (&output)[AudioBlock::capacity * 2])
    {
        if (!available()) return 0;
        lastBeat_ = static_cast<LONG64>(GetTickCount64());
        InterlockedExchange64(&block_->consumerTickMs, lastBeat_);
        const LONG before = block_->sequence;
        MemoryBarrier();
        if (before & 1) return 0;
        const auto end = readShared(block_->frames);
        constexpr auto capacity = AudioBlock::capacity;
        const auto delta = static_cast<std::uint64_t>(end) - static_cast<std::uint64_t>(cursor_);
        const auto count = delta > capacity ? capacity : static_cast<unsigned>(delta);
        if (!count) return 0;
        const auto offset = (static_cast<unsigned>(end) - count) % capacity;
        const auto first = count < capacity - offset ? count : capacity - offset;
        std::memcpy(output, block_->samples + offset * 2, first * 2 * sizeof(float));
        std::memcpy(output + first * 2, block_->samples, (count - first) * 2 * sizeof(float));
        MemoryBarrier();
        if (before != block_->sequence || generation_ != block_->generation) return 0;
        cursor_ = end;
        return count;
    }

private:
    AudioBlock *block_ = nullptr;
    LONG generation_ = 0;
    LONG64 cursor_ = 0;
    LONG64 lastBeat_ = 0;
};
} // namespace fmc_obs
