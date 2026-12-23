// SPDX-License-Identifier: GPL-2.0-or-later
#include "publisher.h"

#include <obs-module.h>

#include <sddl.h>

#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
using fmc_obs::State;

namespace {

constexpr wchar_t kOwnerMutexName[] = L"Local\\FluxMeshCast.ObsVideo.v1.Owner";
constexpr ULONGLONG kRetryIntervalMs = 1000;
// 留出多次心跳余量；读端接入仍在下一帧响应。
constexpr ULONGLONG kIdleUpdateMs = fmc_obs::kProducerTimeoutMs / 4;

// 只允许当前用户访问，并把完整性级别标为中：OBS 以管理员身份运行时，
// 普通权限的 FluxMeshCast 仍然能打开。
class UserSecurity {
public:
    UserSecurity()
    {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
            return;
        }
        DWORD size = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        std::vector<unsigned char> buffer(size);
        LPWSTR sid = nullptr;
        if (size != 0 && GetTokenInformation(token, TokenUser, buffer.data(), size, &size)
            && ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buffer.data())->User.Sid,
                                      &sid)) {
            const std::wstring sddl =
                std::wstring(L"D:P(A;;GA;;;SY)(A;;GA;;;") + sid + L")S:(ML;;NW;;;ME)";
            LocalFree(sid);
            ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl.c_str(), SDDL_REVISION_1, &attributes_.lpSecurityDescriptor, nullptr);
        }
        CloseHandle(token);
    }
    ~UserSecurity()
    {
        if (attributes_.lpSecurityDescriptor != nullptr) {
            LocalFree(attributes_.lpSecurityDescriptor);
        }
    }
    UserSecurity(const UserSecurity &) = delete;
    UserSecurity &operator=(const UserSecurity &) = delete;

    SECURITY_ATTRIBUTES *get()
    {
        return attributes_.lpSecurityDescriptor != nullptr ? &attributes_ : nullptr;
    }

private:
    SECURITY_ATTRIBUTES attributes_{sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};
};

void onAudio(void *param, size_t, audio_data *data)
{
    if (data && data->data[0]) {
        static_cast<fmc_obs::AudioBlock *>(param)->publish(
            reinterpret_cast<const float *>(data->data[0]), data->frames);
    }
}

std::uint64_t adapterLuid(ID3D11Device *device)
{
    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgiDevice)))
        || FAILED(dxgiDevice->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc))) {
        return 0;
    }
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(desc.AdapterLuid.HighPart)) << 32)
        | desc.AdapterLuid.LowPart;
}

bool isBgra8(DXGI_FORMAT format)
{
    return format == DXGI_FORMAT_B8G8R8A8_TYPELESS || format == DXGI_FORMAT_B8G8R8A8_UNORM
        || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
}

} // namespace

Publisher::~Publisher()
{
    close();
}

bool Publisher::openChannel()
{
    if (block_ != nullptr) {
        return true;
    }
    const ULONGLONG now = GetTickCount64();
    if (now < nextOpenAttemptMs_) {
        return false;
    }
    nextOpenAttemptMs_ = now + kRetryIntervalMs;

    UserSecurity security;
    if (owner_ == nullptr) {
        owner_ = CreateMutexW(security.get(), FALSE, kOwnerMutexName);
        if (owner_ == nullptr) {
            return false;
        }
    }
    // 同时开了多个 OBS 时只有第一个发布；它退出后由下一个接手。
    const DWORD wait = WaitForSingleObject(owner_, 0);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        return false;
    }

    mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, security.get(), PAGE_READWRITE, 0,
                                  sizeof(fmc_obs::SharedBlock), fmc_obs::kMappingName);
    frameEvent_ = CreateEventW(security.get(), FALSE, FALSE, fmc_obs::kFrameEventName);
    if (mapping_ != nullptr && frameEvent_ != nullptr) {
        block_ = static_cast<fmc_obs::SharedBlock *>(
            MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(fmc_obs::SharedBlock)));
    }
    if (block_ == nullptr) {
        blog(LOG_WARNING, "[fluxmeshcast] cannot create shared memory (error %lu)", GetLastError());
        if (mapping_ != nullptr) {
            CloseHandle(mapping_);
            mapping_ = nullptr;
        }
        if (frameEvent_ != nullptr) {
            CloseHandle(frameEvent_);
            frameEvent_ = nullptr;
        }
        ReleaseMutex(owner_);
        return false;
    }

    using namespace fmc_obs;
    audioMapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, security.get(),
                                       PAGE_READWRITE, 0, sizeof(AudioBlock), kAudioMapping);
    if (audioMapping_) {
        audio_ = static_cast<AudioBlock *>(
            MapViewOfFile(audioMapping_, FILE_MAP_WRITE, 0, 0, sizeof(AudioBlock)));
        if (audio_) {
            InterlockedIncrement(&audio_->generation);
            InterlockedExchange(&audio_->sequence, 0);
            InterlockedExchange64(&audio_->frames, 0);
            InterlockedExchange64(&audio_->consumerTickMs, 0);
        }
    }

    // 客户端可能仍持有上一个 OBS 留下的映射：沿用其中的代数和顺序锁，
    // 保证客户端能发现纹理已经换过。
    if ((block_->sequence & 1) != 0) {
        InterlockedIncrement(&block_->sequence);
    }
    description_ = {};
    description_.generation = block_->description.generation + 1;
    frameId_ = static_cast<std::uint64_t>(fmc_obs::readShared(block_->latest)) >> 2;
    block_->version = fmc_obs::kProtocolVersion;
    block_->obsProcessId = GetCurrentProcessId();
    fmc_obs::writeDescription(*block_, description_);
    InterlockedExchange64(&block_->producerTickMs, static_cast<LONG64>(now));
    InterlockedExchange(&block_->magic, static_cast<LONG>(fmc_obs::kMagic));
    return true;
}

void Publisher::setState(State state)
{
    if (description_.state != state) {
        description_.state = state;
        fmc_obs::writeDescription(*block_, description_);
    }
}

void Publisher::releaseTextures()
{
    if (!slots_[0].texture) {
        return;
    }
    for (Slot &slot : slots_) {
        slot = {};
    }
    context_.Reset();
    device_.Reset();
    for (std::uint64_t &handle : description_.handles) {
        handle = 0;
    }
    ++description_.generation;
    description_.state = State::Idle;
    fmc_obs::writeDescription(*block_, description_);
}

bool Publisher::createTextures(ID3D11Device *device, UINT width, UINT height)
{
    releaseTextures();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

    std::array<Slot, fmc_obs::kSlotCount> slots;
    fmc_obs::Description next = description_;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        ComPtr<IDXGIResource> resource;
        HANDLE handle = nullptr;
        HRESULT hr = device->CreateTexture2D(&desc, nullptr, &slots[i].texture);
        if (SUCCEEDED(hr)) {
            hr = slots[i].texture.As(&slots[i].mutex);
        }
        if (SUCCEEDED(hr)) {
            hr = slots[i].texture.As(&resource);
        }
        if (SUCCEEDED(hr)) {
            hr = resource->GetSharedHandle(&handle);
        }
        if (FAILED(hr)) {
            blog(LOG_WARNING, "[fluxmeshcast] cannot create shared texture %ux%u (0x%08lX)", width,
                 height, static_cast<unsigned long>(hr));
            return false;
        }
        next.handles[i] = reinterpret_cast<std::uintptr_t>(handle);
    }

    slots_ = std::move(slots);
    device_ = device;
    device->GetImmediateContext(&context_);
    next.state = State::Streaming;
    next.width = width;
    next.height = height;
    next.adapterLuid = adapterLuid(device);
    ++next.generation;
    description_ = next;
    lastSlot_ = fmc_obs::kSlotCount - 1;
    // 先清空再公布新纹理，客户端不会拿旧下标去读还没写过的纹理。
    ++frameId_;
    InterlockedExchange64(&block_->latest, 0);
    fmc_obs::writeDescription(*block_, description_);
    blog(LOG_INFO, "[fluxmeshcast] sharing program output %ux%u", width, height);
    return true;
}

void Publisher::copyFrame(ID3D11Texture2D *source)
{
    // 从最旧的纹理开始找；客户端正在读的那块直接跳过，绝不让 OBS 等待。
    for (std::uint32_t offset = 1; offset < fmc_obs::kSlotCount; ++offset) {
        const std::uint32_t index = (lastSlot_ + offset) % fmc_obs::kSlotCount;
        Slot &slot = slots_[index];
        const HRESULT hr = slot.mutex->AcquireSync(fmc_obs::kMutexKey, 0);
        if (hr == static_cast<HRESULT>(WAIT_TIMEOUT)) {
            continue;
        }
        if (hr != S_OK) {
            // 客户端持锁时崩溃（WAIT_ABANDONED）或设备丢失：下一帧重建。
            releaseTextures();
            return;
        }
        context_->CopyResource(slot.texture.Get(), source);
        // 释放时驱动会提交命令，客户端拿到锁后看到的一定是完整画面。
        if (FAILED(slot.mutex->ReleaseSync(fmc_obs::kMutexKey))) {
            releaseTextures();
            return;
        }
        lastSlot_ = index;
        ++frameId_;
        InterlockedExchange64(&block_->latest, static_cast<LONG64>((frameId_ << 2) | index));
        SetEvent(frameEvent_);
        return;
    }
}

void Publisher::onFrameRendered()
{
    if (!openChannel()) {
        return;
    }
    const ULONGLONG now = GetTickCount64();
    const auto active = [now](const volatile LONG64 &tick) {
        const auto last = fmc_obs::readShared(tick);
        return last > 0 && static_cast<LONG64>(now) - last <= fmc_obs::kConsumerTimeoutMs;
    };
    const bool videoWanted = active(block_->consumerTickMs);
    const bool wanted = audio_ && active(audio_->consumerTickMs);
    if (!videoWanted && !slots_[0].texture && wanted == audioConnected_
        && now < nextIdleUpdateMs_) {
        return;
    }
    nextIdleUpdateMs_ = now + kIdleUpdateMs;
    InterlockedExchange64(&block_->producerTickMs, static_cast<LONG64>(now));

    if (audio_) {
        InterlockedExchange64(&audio_->producerTickMs, static_cast<LONG64>(now));
        if (wanted && !audioConnected_) {
            const audio_convert_info format{48000, AUDIO_FORMAT_FLOAT, SPEAKERS_STEREO, false};
            obs_add_raw_audio_callback(0, &format, onAudio, audio_);
        } else if (!wanted && audioConnected_) {
            obs_remove_raw_audio_callback(0, onAudio, audio_);
        }
        audioConnected_ = wanted;
    }

    // 即使主画布暂不可用，也要及时释放已无读者的纹理。
    if (!videoWanted && slots_[0].texture) {
        blog(LOG_INFO, "[fluxmeshcast] no active reader, sharing paused");
        releaseTextures();
    }
    if (gs_get_device_type() != GS_DEVICE_DIRECT3D_11) {
        setState(State::UnsupportedRenderer);
        return;
    }
    // OBS 有多个画面混合时，每个都会触发回调；主画面没渲染完时返回空。
    gs_texture_t *main = obs_get_main_texture();
    if (main == nullptr) {
        return;
    }
    const std::uint64_t videoTime = obs_get_video_frame_time();
    if (videoTime == lastVideoTime_) {
        return;
    }
    lastVideoTime_ = videoTime;

    auto *source = static_cast<ID3D11Texture2D *>(gs_texture_get_obj(main));
    auto *device = static_cast<ID3D11Device *>(gs_get_device_obj());
    if (source == nullptr || device == nullptr) {
        return;
    }
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    if (!isBgra8(desc.Format)) {
        releaseTextures();
        setState(State::UnsupportedFormat);
        return;
    }

    if (!videoWanted) {
        // 同时公布当前画布尺寸，客户端列表里可以直接显示。
        if (description_.state != State::Idle || description_.width != desc.Width
            || description_.height != desc.Height) {
            description_.state = State::Idle;
            description_.width = desc.Width;
            description_.height = desc.Height;
            fmc_obs::writeDescription(*block_, description_);
        }
        return;
    }

    if (!slots_[0].texture || device_.Get() != device || description_.width != desc.Width
        || description_.height != desc.Height) {
        if (now < nextCreateAttemptMs_) {
            return;
        }
        if (!createTextures(device, desc.Width, desc.Height)) {
            nextCreateAttemptMs_ = now + kRetryIntervalMs;
            setState(State::Error);
            return;
        }
    }
    copyFrame(source);
}

void Publisher::close()
{
    if (audio_) {
        if (audioConnected_) obs_remove_raw_audio_callback(0, onAudio, audio_);
        audioConnected_ = false;
        InterlockedExchange64(&audio_->producerTickMs, 0);
        UnmapViewOfFile(audio_);
        audio_ = nullptr;
    }
    if (block_ != nullptr) {
        releaseTextures();
        InterlockedExchange64(&block_->producerTickMs, 0);
        // 叫醒正在等帧的客户端，让它立刻发现 OBS 已退出。
        SetEvent(frameEvent_);
        UnmapViewOfFile(block_);
        block_ = nullptr;
    }
    nextIdleUpdateMs_ = 0;
    for (HANDLE *handle : {&audioMapping_, &mapping_, &frameEvent_, &owner_}) {
        if (*handle != nullptr) {
            CloseHandle(*handle);
            *handle = nullptr;
        }
    }
}
