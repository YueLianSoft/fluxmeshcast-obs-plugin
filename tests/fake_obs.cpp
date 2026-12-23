// SPDX-License-Identifier: GPL-2.0-or-later
//
// 只实现插件用到的 libobs 函数，背后是一台真实的 D3D11 设备。
#include "fake_obs.h"
#include <media-io/audio-io.h>

#include <d3d11.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <vector>

using Microsoft::WRL::ComPtr;
#define FAKE_EXPORT extern "C" __declspec(dllexport)
using Rendered = void (*)(void *);

namespace {
ComPtr<ID3D11Device> g_device;
ComPtr<ID3D11DeviceContext> g_context;
ComPtr<ID3D11Texture2D> g_canvas;
ComPtr<ID3D11RenderTargetView> g_target;
std::recursive_mutex g_graphics;
std::vector<std::pair<Rendered, void *>> g_callbacks;
std::uint64_t g_videoTime = 0;
} // namespace

static audio_output_callback_t mixCallback = nullptr;
static void *mixParam = nullptr;

FAKE_EXPORT void obs_add_raw_audio_callback(size_t track, const audio_convert_info *format,
                                            audio_output_callback_t callback, void *param)
{
    if (!track && format->samples_per_sec == 48000 && format->format == AUDIO_FORMAT_FLOAT
        && format->speakers == SPEAKERS_STEREO) {
        mixCallback = callback;
        mixParam = param;
    }
}

FAKE_EXPORT void obs_remove_raw_audio_callback(size_t track, audio_output_callback_t callback,
                                               void *param)
{
    if (!track && callback == mixCallback && param == mixParam) mixCallback = nullptr;
}

bool fakeObsMix(float *samples, unsigned frames)
{
    if (!mixCallback) return false;
    audio_data data{};
    data.frames = frames;
    data.data[0] = reinterpret_cast<uint8_t *>(samples);
    mixCallback(mixParam, 0, &data);
    return true;
}

FAKE_EXPORT void blog(int, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    putchar('\n');
}
FAKE_EXPORT void *gs_get_device_obj() { return g_device.Get(); }
FAKE_EXPORT int gs_get_device_type() { return 2; }
FAKE_EXPORT void *gs_texture_get_obj(void *texture) { return texture; }
static unsigned canvasQueries = 0;
FAKE_EXPORT void *obs_get_main_texture()
{
    ++canvasQueries;
    return g_canvas.Get();
}
unsigned fakeObsCanvasQueries() { return canvasQueries; }

// 只测渲染回调，不计入清屏、提交和等待帧的耗时。
std::int64_t fakeObsIdleBatch(unsigned count)
{
    std::scoped_lock lock(g_graphics);
    const auto start = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < count; ++i) {
        ++g_videoTime;
        for (const auto &[callback, param] : g_callbacks) {
            callback(param);
        }
    }
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - start).count();
}
FAKE_EXPORT std::uint64_t obs_get_video_frame_time() { return g_videoTime; }
FAKE_EXPORT void obs_enter_graphics() { g_graphics.lock(); }
FAKE_EXPORT void obs_leave_graphics() { g_graphics.unlock(); }
FAKE_EXPORT void obs_add_main_rendered_callback(Rendered callback, void *param)
{
    std::scoped_lock lock(g_graphics);
    g_callbacks.emplace_back(callback, param);
}
FAKE_EXPORT void obs_remove_main_rendered_callback(Rendered callback, void *param)
{
    std::scoped_lock lock(g_graphics);
    std::erase(g_callbacks, std::pair(callback, param));
}

bool fakeObsStart()
{
    return SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                       D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                       D3D11_SDK_VERSION, &g_device, nullptr, &g_context));
}

void fakeObsSetCanvas(std::uint32_t width, std::uint32_t height, bool hdr)
{
    std::scoped_lock lock(g_graphics);
    g_target.Reset();
    g_canvas.Reset();
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    // 与 libobs 一致：SDR 画布是 TYPELESS 纹理。
    desc.Format = hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_device->CreateTexture2D(&desc, nullptr, &g_canvas))) {
        return;
    }
    const CD3D11_RENDER_TARGET_VIEW_DESC view(D3D11_RTV_DIMENSION_TEXTURE2D,
                                              hdr ? desc.Format : DXGI_FORMAT_B8G8R8A8_UNORM);
    g_device->CreateRenderTargetView(g_canvas.Get(), &view, &g_target);
}

std::int64_t fakeObsRenderFrame(std::uint32_t rgb)
{
    std::scoped_lock lock(g_graphics);
    const float color[4] = {static_cast<float>((rgb >> 16) & 255) / 255.0F,
                            static_cast<float>((rgb >> 8) & 255) / 255.0F,
                            static_cast<float>(rgb & 255) / 255.0F, 0.0F};
    // 回调时画布仍绑定为渲染目标，和真实 OBS 相同。
    g_context->OMSetRenderTargets(1, g_target.GetAddressOf(), nullptr);
    g_context->ClearRenderTargetView(g_target.Get(), color);
    ++g_videoTime;
    const auto started = std::chrono::steady_clock::now();
    for (const auto &[callback, param] : g_callbacks) {
        callback(param);
    }
    const auto elapsed = std::chrono::steady_clock::now() - started;
    g_context->Flush();
    return std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count();
}

void fakeObsStop()
{
    std::scoped_lock lock(g_graphics);
    g_target.Reset();
    g_canvas.Reset();
    g_context.Reset();
    g_device.Reset();
}

int fakeObsCallbackCount()
{
    return static_cast<int>(g_callbacks.size());
}
