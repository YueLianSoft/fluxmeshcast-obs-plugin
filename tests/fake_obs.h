// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>

// 测试程序控制假 OBS 用的接口。
__declspec(dllexport) bool fakeObsStart();
__declspec(dllexport) unsigned fakeObsCanvasQueries();
__declspec(dllexport) std::int64_t fakeObsIdleBatch(unsigned count);
__declspec(dllexport) bool fakeObsMix(float *samples, unsigned frames);
__declspec(dllexport) void fakeObsSetCanvas(std::uint32_t width, std::uint32_t height, bool hdr);
// 把画布填成一种颜色（0xRRGGBB）并触发回调，返回回调耗时（微秒）。
__declspec(dllexport) std::int64_t fakeObsRenderFrame(std::uint32_t rgb);
__declspec(dllexport) void fakeObsStop();
__declspec(dllexport) int fakeObsCallbackCount();
