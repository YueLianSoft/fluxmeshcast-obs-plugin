cmake_minimum_required(VERSION 3.24)
project(fluxmeshcast-obs VERSION 0.2.0 LANGUAGES C CXX)

if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "fluxmeshcast-obs 只支持用 MSVC 在 Windows 上构建")
endif()

# 按 OBS 30.0 的头文件编译：OBS 只加载 API 版本不高于自身的插件，
# 所以 30.0 及更新的 OBS 都能用。
set(OBS_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/deps/obs-studio" CACHE PATH "OBS 源码目录")
if(NOT EXISTS "${OBS_SOURCE_DIR}/libobs/obs-module.h")
    message(FATAL_ERROR "缺少 OBS 头文件，请用 scripts/build.ps1 构建，或设置 OBS_SOURCE_DIR")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# 静态链接运行库，用户不必安装 VC++ 运行库。
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/utf-8 /W4 /permissive- /EHsc /external:W0 "/external:I${OBS_SOURCE_DIR}/libobs")
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(obs_machine "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")
else()
    message(FATAL_ERROR "只支持 64 位 OBS")
endif()
set(obs_import_lib "${CMAKE_CURRENT_BINARY_DIR}/obs.lib")
add_custom_command(
    OUTPUT "${obs_import_lib}"
    COMMAND "${CMAKE_AR}" /nologo "/machine:${obs_machine}"
            "/def:${CMAKE_CURRENT_SOURCE_DIR}/src/obs.def" "/out:${obs_import_lib}"
    DEPENDS src/obs.def
    VERBATIM)
add_custom_target(obs_import DEPENDS "${obs_import_lib}")

add_library(fluxmeshcast-obs MODULE
    src/fmc_obs_audio.h
    src/fmc_obs_protocol.h
    src/plugin.cpp
    src/publisher.cpp
    src/publisher.h
    src/version.rc)
add_dependencies(fluxmeshcast-obs obs_import)
target_compile_definitions(fluxmeshcast-obs PRIVATE FMC_OBS_PLUGIN_VERSION="${PROJECT_VERSION}")
target_link_libraries(fluxmeshcast-obs PRIVATE "${obs_import_lib}" d3d11 dxgi dxguid advapi32)

include(CTest)
if(BUILD_TESTING)
    # 假 OBS：导出同名函数的 obs.dll，加上驱动插件的小程序，不装 OBS 也能测。
    add_library(fake_obs SHARED tests/fake_obs.cpp tests/fake_obs.h)
    set_target_properties(fake_obs PROPERTIES OUTPUT_NAME obs
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fake")
    target_link_libraries(fake_obs PRIVATE d3d11 dxgi dxguid)
    add_executable(fake-obs-host tests/fake_obs_host.cpp src/fmc_obs_protocol.h)
    target_include_directories(fake-obs-host PRIVATE src)
    target_link_libraries(fake-obs-host PRIVATE fake_obs d3d11 dxgi dxguid)
    add_dependencies(fake-obs-host fluxmeshcast-obs)
    add_test(NAME plugin-publishes COMMAND fake-obs-host --self-test
             $<TARGET_FILE:fluxmeshcast-obs>)
    set_tests_properties(plugin-publishes PROPERTIES TIMEOUT 60)
endif()
