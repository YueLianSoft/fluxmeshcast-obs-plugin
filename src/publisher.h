// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "fmc_obs_audio.h"

#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>

// 除构造外，所有方法都只能在 OBS 图形上下文内调用。
class Publisher {
public:
    Publisher() = default;
    ~Publisher();
    Publisher(const Publisher &) = delete;
    Publisher &operator=(const Publisher &) = delete;

    void onFrameRendered();
    void close();

private:
    struct Slot {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> mutex;
    };

    bool openChannel();
    void setState(fmc_obs::State state);
    void releaseTextures();
    bool createTextures(ID3D11Device *device, UINT width, UINT height);
    void copyFrame(ID3D11Texture2D *source);

    fmc_obs::AudioBlock *audio_ = nullptr;
    bool audioConnected_ = false;
    HANDLE audioMapping_ = nullptr;
    HANDLE owner_ = nullptr;
    HANDLE mapping_ = nullptr;
    HANDLE frameEvent_ = nullptr;
    fmc_obs::SharedBlock *block_ = nullptr;
    ULONGLONG nextOpenAttemptMs_ = 0;
    ULONGLONG nextIdleUpdateMs_ = 0;
    ULONGLONG nextCreateAttemptMs_ = 0;

    fmc_obs::Description description_{};
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    std::array<Slot, fmc_obs::kSlotCount> slots_;
    std::uint32_t lastSlot_ = 0;
    std::uint64_t frameId_ = 0;
    std::uint64_t lastVideoTime_ = 0;
};
