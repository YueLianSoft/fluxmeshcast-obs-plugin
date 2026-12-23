// SPDX-License-Identifier: GPL-2.0-or-later
//
// fake-obs-host --self-test <插件.dll>              自动测试
// fake-obs-host --run <插件.dll> <秒> [WxH] [hdr]   模拟一个运行中的 OBS，供客户端联调；
//                                                   每秒换一种颜色，运行一半时画布变为 1280x720
#include "fake_obs.h"
#include "fmc_obs_audio.h"

#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
using fmc_obs::State;

namespace {

int g_failures = 0;

void expect(bool condition, const char *what)
{
    printf("%s: %s\n", condition ? "ok  " : "FAIL", what);
    g_failures += condition ? 0 : 1;
}

struct Plugin {
    HMODULE module = nullptr;
    void (*unload)() = nullptr;

    bool load(const char *path)
    {
        module = LoadLibraryA(path);
        if (module == nullptr) {
            printf("LoadLibrary failed: %lu\n", GetLastError());
            return false;
        }
        // 与 libobs 相同的加载顺序；这三个导出缺一个 OBS 都会拒绝加载。
        const auto setPointer =
            reinterpret_cast<void (*)(void *)>(GetProcAddress(module, "obs_module_set_pointer"));
        const auto version =
            reinterpret_cast<std::uint32_t (*)()>(GetProcAddress(module, "obs_module_ver"));
        const auto loadModule =
            reinterpret_cast<bool (*)()>(GetProcAddress(module, "obs_module_load"));
        unload = reinterpret_cast<void (*)()>(GetProcAddress(module, "obs_module_unload"));
        if (setPointer == nullptr || version == nullptr || loadModule == nullptr) {
            printf("missing module exports\n");
            return false;
        }
        printf("libobs API version %u.%u\n", version() >> 24, (version() >> 16) & 255);
        setPointer(nullptr);
        return loadModule();
    }
};

// 最小的读方，行为与 FluxMeshCast 客户端一致。
struct Reader {
    HANDLE mapping = nullptr;
    fmc_obs::SharedBlock *block = nullptr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;

    ~Reader()
    {
        if (block) UnmapViewOfFile(block);
        if (mapping) CloseHandle(mapping);
    }

    bool open()
    {
        mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, fmc_obs::kMappingName);
        if (mapping == nullptr) {
            return false;
        }
        block = static_cast<fmc_obs::SharedBlock *>(
            MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(*block)));
        return block != nullptr
            && SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr,
                                           0, D3D11_SDK_VERSION, &device, nullptr, &context));
    }
    void beat() { InterlockedExchange64(&block->consumerTickMs, GetTickCount64()); }
    fmc_obs::Description describe()
    {
        fmc_obs::Description result{};
        expect(fmc_obs::readDescription(*block, result), "description readable");
        return result;
    }
    // 返回中心像素 0xRRGGBB，失败返回 -1。
    long centerPixel()
    {
        const auto description = describe();
        const std::int64_t latest = fmc_obs::readShared(block->latest);
        if (description.state != State::Streaming || latest == 0) {
            return -1;
        }
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<IDXGIKeyedMutex> mutex;
        if (FAILED(device->OpenSharedResource(
                reinterpret_cast<HANDLE>(
                    static_cast<std::uintptr_t>(description.handles[latest & 3])),
                IID_PPV_ARGS(&texture)))
            || FAILED(texture.As(&mutex))) {
            return -1;
        }
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))
            || mutex->AcquireSync(fmc_obs::kMutexKey, 100) != S_OK) {
            return -1;
        }
        context->CopyResource(staging.Get(), texture.Get());
        mutex->ReleaseSync(fmc_obs::kMutexKey);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
            return -1;
        }
        const auto *pixel = static_cast<const unsigned char *>(mapped.pData)
            + static_cast<std::size_t>(desc.Height / 2) * mapped.RowPitch + desc.Width / 2 * 4U;
        const long result = (pixel[2] << 16) | (pixel[1] << 8) | pixel[0];
        context->Unmap(staging.Get(), 0);
        return result;
    }
};

int selfTest(const char *path)
{
    Plugin plugin;
    if (!fakeObsStart()) {
        printf("no D3D11 hardware device\n");
        return 1;
    }
    fakeObsSetCanvas(1920, 1080, false);
    expect(plugin.load(path), "plugin loads");
    expect(fakeObsCallbackCount() == 1, "callback registered");
    if (g_failures != 0) {
        return 1;
    }
    fakeObsRenderFrame(0x102030);

    const auto queries = fakeObsCanvasQueries();
    fakeObsIdleBatch(1000);
    expect(fakeObsCanvasQueries() - queries <= 1, "idle frames skip canvas queries");

    fmc_obs::AudioReader audio;
    float input[2048]{0.25f, -0.5f};
    float output[fmc_obs::AudioBlock::capacity * 2]{};
    expect(!fakeObsMix(input, 1024), "no audio callback without demand");
    expect(audio.available() && audio.read(output) == 0, "audio opens idle");
    fakeObsRenderFrame(0x102030);
    for (int i = 0; i < 12; ++i) {
        input[0] = i / 16.0f;
        expect(fakeObsMix(input, 1000), "track one connected with stereo float conversion");
        expect(audio.read(output) == 1000 && output[0] == input[0] && output[1] == input[1],
               "interleaved stereo survives wrap");
        expect(audio.read(output) == 0, "samples consumed once");
    }

    audio.reset();
    Sleep(320);
    fakeObsRenderFrame(0x102030);
    expect(!fakeObsMix(input, 1024), "audio stops promptly after a normal disconnect");
    expect(audio.read(output) == 0, "reopened reader skips buffered samples");
    fakeObsRenderFrame(0x102030);
    expect(fakeObsMix(input, 1024), "audio reconnect wakes immediately");

    Reader reader;
    expect(reader.open(), "reader opens channel");
    if (g_failures != 0) {
        return 1;
    }
    auto description = reader.describe();
    expect(description.state == State::Idle, "idle without a reader");
    expect(description.width == 1920 && description.height == 1080, "idle state reports canvas size");
    expect(fmc_obs::readShared(reader.block->latest) == 0, "nothing copied without a reader");

    reader.beat();
    for (const std::uint32_t color : {0xFF0000U, 0x00FF00U, 0x0000FFU, 0x123456U, 0xABCDEFU}) {
        fakeObsRenderFrame(color);
        expect(reader.centerPixel() == static_cast<long>(color), "latest frame has rendered color");
    }

    const auto before = reader.describe();
    fakeObsSetCanvas(1280, 720, false);
    fakeObsRenderFrame(0x445566);
    description = reader.describe();
    expect(description.width == 1280 && description.height == 720
               && description.generation != before.generation,
           "canvas resize republishes textures");
    expect(reader.centerPixel() == 0x445566, "frame after resize");

    // 读方一直占着一块纹理，OBS 仍能继续发布，也不会被卡住。
    {
        ComPtr<ID3D11Texture2D> held;
        ComPtr<IDXGIKeyedMutex> mutex;
        const auto slot = fmc_obs::readShared(reader.block->latest) & 3;
        reader.device->OpenSharedResource(
            reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(description.handles[slot])),
            IID_PPV_ARGS(&held));
        held.As(&mutex);
        expect(mutex->AcquireSync(fmc_obs::kMutexKey, 0) == S_OK, "reader holds a texture");
        std::int64_t slowest = 0;
        const auto first = fmc_obs::readShared(reader.block->latest) >> 2;
        for (int i = 0; i < 30; ++i) {
            slowest = std::max(slowest, fakeObsRenderFrame(0x010101U * static_cast<unsigned>(i)));
        }
        expect((fmc_obs::readShared(reader.block->latest) >> 2) == first + 30,
               "publishes every frame while a texture is held");
        printf("slowest callback while held: %lld us\n", static_cast<long long>(slowest));
        mutex->ReleaseSync(fmc_obs::kMutexKey);
    }

    fakeObsSetCanvas(1280, 720, true);
    fakeObsRenderFrame(0xFFFFFF);
    expect(reader.describe().state == State::UnsupportedFormat, "HDR canvas reported");
    fakeObsSetCanvas(1280, 720, false);
    fakeObsRenderFrame(0x778899);
    expect(reader.centerPixel() == 0x778899, "recovers after HDR");

    InterlockedExchange64(&reader.block->consumerTickMs,
                          static_cast<LONG64>(GetTickCount64()) - fmc_obs::kConsumerTimeoutMs - 1);
    fakeObsRenderFrame(0x000001);
    expect(reader.describe().state == State::Idle, "stops when the reader goes away");

    reader.beat();
    fakeObsRenderFrame(0x234567);
    expect(reader.centerPixel() == 0x234567, "idle publisher wakes on the next frame");
    const auto beat = fmc_obs::readShared(reader.block->consumerTickMs);
    fmc_obs::retireConsumer(reader.block->consumerTickMs, beat - 1);
    expect(fmc_obs::readShared(reader.block->consumerTickMs) == beat,
           "older reader cannot shorten a newer heartbeat");
    fmc_obs::retireConsumer(reader.block->consumerTickMs, beat);
    fakeObsRenderFrame(0x234567);
    expect(reader.describe().state == State::Streaming, "short handoff keeps textures alive");
    Sleep(320);
    fakeObsRenderFrame(0x234567);
    expect(reader.describe().state == State::Idle, "preview releases textures promptly");

    plugin.unload();
    expect(!audio.available() && !fakeObsMix(input, 1024), "audio disconnected on unload");
    expect(fakeObsCallbackCount() == 0, "callback removed on unload");
    expect(fmc_obs::readShared(reader.block->producerTickMs) == 0, "unload marks producer gone");
    fakeObsStop();
    printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}

int idleBench(const char *path)
{
    Plugin plugin;
    if (!fakeObsStart()) return 1;
    fakeObsSetCanvas(1920, 1080, false);
    if (!plugin.load(path)) return 1;
    fakeObsRenderFrame(0x123456);
    fakeObsIdleBatch(10000);
    const auto before = fakeObsCanvasQueries();
    constexpr unsigned count = 100000;
    std::vector<std::int64_t> times;
    for (int i = 0; i < 21; ++i) times.push_back(fakeObsIdleBatch(count));
    std::sort(times.begin(), times.end());
    printf("idle median %.2f ns/callback, %u canvas queries for %zu callbacks\n",
           static_cast<double>(times[times.size() / 2]) / count,
           fakeObsCanvasQueries() - before, times.size() * count);
    plugin.unload();
    fakeObsStop();
    return 0;
}

int run(int argc, char **argv)
{
    unsigned width = 1920;
    unsigned height = 1080;
    bool hdr = false;
    const double seconds = atof(argv[3]);
    for (int i = 4; i < argc; ++i) {
        if (strcmp(argv[i], "hdr") == 0) {
            hdr = true;
        } else {
            sscanf_s(argv[i], "%ux%u", &width, &height);
        }
    }
    Plugin plugin;
    if (!fakeObsStart()) {
        return 1;
    }
    fakeObsSetCanvas(width, height, hdr);
    if (!plugin.load(argv[2])) {
        return 1;
    }
    constexpr std::uint32_t kColors[] = {0xC03030, 0x30C030, 0x3030C0, 0xC0C030};
    const auto interval = std::chrono::microseconds(16'667);
    const auto started = std::chrono::steady_clock::now();
    auto next = started;
    std::vector<std::int64_t> costs;
    // 每帧 800 个采样点，60 fps 时为 48 kHz。三帧正好是 22 个完整周期。
    float tone[2400 * 2];
    for (int i = 0; i < 2400; ++i) {
        tone[2 * i] = tone[2 * i + 1] = 0.1f * std::sin(6.2831853f * 440 * i / 48000);
    }
    bool resized = false;
    while (true) {
        const double elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        if (elapsed >= seconds) {
            break;
        }
        if (!resized && elapsed >= seconds / 2) {
            resized = true;
            fakeObsSetCanvas(1280, 720, hdr);
        }
        costs.push_back(fakeObsRenderFrame(kColors[static_cast<int>(elapsed) % 4]));
        fakeObsMix(tone + ((costs.size() - 1) % 3) * 1600, 800);
        next += interval;
        std::this_thread::sleep_until(next);
    }
    std::sort(costs.begin(), costs.end());
    printf("%zu frames, callback median %lld us, p99 %lld us, max %lld us\n", costs.size(),
           static_cast<long long>(costs[costs.size() / 2]),
           static_cast<long long>(costs[costs.size() * 99 / 100]),
           static_cast<long long>(costs.back()));
    plugin.unload();
    fakeObsStop();
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc >= 3 && strcmp(argv[1], "--idle-bench") == 0) {
        return idleBench(argv[2]);
    }
    if (argc >= 3 && strcmp(argv[1], "--self-test") == 0) {
        return selfTest(argv[2]);
    }
    if (argc >= 4 && strcmp(argv[1], "--run") == 0) {
        return run(argc, argv);
    }
    printf("usage: fake-obs-host --self-test <plugin.dll> | --idle-bench <plugin.dll> | --run <plugin.dll> <seconds> [WxH] [hdr]\n");
    return 2;
}
