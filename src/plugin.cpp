// SPDX-License-Identifier: GPL-2.0-or-later
//
// 按需共享 OBS 主画布和第 1 音轨，供 FluxMeshCast 读取。
#include "publisher.h"

#include <obs-module.h>

#include <memory>

OBS_DECLARE_MODULE()

namespace {

std::unique_ptr<Publisher> g_publisher;

void onMainRendered(void *)
{
    // OBS 图形线程，已在图形上下文内。
    g_publisher->onFrameRendered();
}

} // namespace

MODULE_EXPORT const char *obs_module_name(void)
{
    return "FluxMeshCast";
}

MODULE_EXPORT const char *obs_module_description(void)
{
    return "Shares OBS program video and audio with FluxMeshCast on this PC";
}

bool obs_module_load(void)
{
    g_publisher = std::make_unique<Publisher>();
    obs_add_main_rendered_callback(onMainRendered, nullptr);
    blog(LOG_INFO, "[fluxmeshcast] plugin loaded (version %s)", FMC_OBS_PLUGIN_VERSION);
    return true;
}

void obs_module_unload(void)
{
    if (!g_publisher) {
        return;
    }
    // 返回后不会再有回调在执行。
    obs_remove_main_rendered_callback(onMainRendered, nullptr);
    obs_enter_graphics();
    g_publisher->close();
    obs_leave_graphics();
    g_publisher.reset();
}
