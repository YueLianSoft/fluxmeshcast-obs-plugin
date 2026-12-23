// SPDX-License-Identifier: MIT
//
// FluxMeshCast OBS 插件与客户端之间的共享内存协议（v1）。
//
// 本文件单独以 MIT 许可发布，两个仓库各存一份，内容必须完全一致：
//   fmc-obs-plugin/src/fmc_obs_protocol.h
//   FluxMeshCast/src/capture/fmc_obs_protocol.h
// 改动布局或含义时必须升级 kProtocolVersion 和对象名里的版本号。
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>

namespace fmc_obs {

inline constexpr wchar_t kMappingName[] = L"Local\\FluxMeshCast.ObsVideo.v1";
// 自动重置事件，每发布一帧置位一次。只用来提前唤醒，是否有新帧以 latest 为准。
inline constexpr wchar_t kFrameEventName[] = L"Local\\FluxMeshCast.ObsVideo.v1.Frame";

inline constexpr std::uint32_t kMagic = 0x4F434D46; // "FMCO"
inline constexpr std::uint32_t kProtocolVersion = 1;
inline constexpr std::uint32_t kSlotCount = 3;
inline constexpr std::uint32_t kMaximumDimension = 16384;

// 双方的心跳都用 GetTickCount64。超过这个时长没更新即视为对方不在。
inline constexpr std::int64_t kProducerTimeoutMs = 2000;
inline constexpr std::int64_t kConsumerTimeoutMs = 3000;

// 每块纹理用 IDXGIKeyedMutex 同步，双方都用键 0 获取和释放。
inline constexpr std::uint64_t kMutexKey = 0;

enum class State : std::uint32_t {
    // OBS 在运行，但没有客户端在读，纹理未创建。
    Idle = 0,
    // handles 有效，正在逐帧发布。
    Streaming = 1,
    // OBS 画布不是 8 位 SDR（HDR 画布），暂不支持。
    UnsupportedFormat = 2,
    // OBS 没有使用 Direct3D 11 渲染。
    UnsupportedRenderer = 3,
    // 创建共享纹理失败。
    Error = 4,
};

struct Description {
    State state;
    std::uint32_t width;
    std::uint32_t height;
    // 每次重建或释放纹理时递增；变化后必须重新打开 handles。
    std::uint32_t generation;
    // OBS 渲染所在显卡，高 32 位是 LUID.HighPart。
    std::uint64_t adapterLuid;
    // DXGI 旧式共享句柄（IDXGIResource::GetSharedHandle），BGRA8 UNORM。
    std::uint64_t handles[kSlotCount];
};

struct SharedBlock {
    // 初始化时最后写 magic，读方先检查它。
    volatile LONG magic;
    std::uint32_t version;
    // description 的顺序锁：奇数表示正在写。
    volatile LONG sequence;
    std::uint32_t obsProcessId;
    Description description;
    // (帧序号 << 2) | 纹理下标；0 表示还没有帧。
    volatile LONG64 latest;
    volatile LONG64 producerTickMs;
    // 由客户端写入。插件只在客户端活跃时才拷贝画面。
    volatile LONG64 consumerTickMs;
};

static_assert(sizeof(Description) == 48);
static_assert(offsetof(SharedBlock, description) == 16);
static_assert(offsetof(SharedBlock, latest) == 64);
static_assert(sizeof(SharedBlock) == 88);

inline std::int64_t readShared(const volatile LONG64 &value)
{
    // 映射可能只读，不能用 Interlocked*；x64/ARM64 上对齐的 64 位读取是原子的。
    const std::int64_t result = value;
    MemoryBarrier();
    return result;
}

// 读端正常离开时只缩短自己的最后一次心跳。保留短暂交接期，避免缩略图
// 切换到正式采集时反复创建纹理，也让并发读端有时间刷新心跳。
inline void retireConsumer(volatile LONG64 &tick, LONG64 lastBeat)
{
    constexpr LONG64 graceMs = 250;
    if (lastBeat == 0) {
        return;
    }
    const auto shortened = static_cast<LONG64>(GetTickCount64()) - kConsumerTimeoutMs + graceMs;
    if (shortened < lastBeat) {
        InterlockedCompareExchange64(&tick, shortened, lastBeat);
    }
}

inline void writeDescription(SharedBlock &block, const Description &description)
{
    InterlockedIncrement(&block.sequence);
    block.description = description;
    InterlockedIncrement(&block.sequence);
}

inline bool readDescription(const SharedBlock &block, Description &description)
{
    for (int attempt = 0; attempt < 100; ++attempt) {
        const LONG before = block.sequence;
        MemoryBarrier();
        if ((before & 1) == 0) {
            description = block.description;
            MemoryBarrier();
            if (block.sequence == before) {
                return true;
            }
        }
        YieldProcessor();
    }
    return false;
}

inline bool isRecent(std::int64_t tickMs, std::int64_t timeoutMs)
{
    const auto now = static_cast<std::int64_t>(GetTickCount64());
    return tickMs > 0 && now - tickMs <= timeoutMs;
}

} // namespace fmc_obs
