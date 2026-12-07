#pragma once

#include "sesame/plugin/IBotContext.h"
#include "sesame/plugin/IPlugin.h"

// 插件与宿主之间的稳定二进制边界。
//
// 规则：
// 1. 只通过 C 链接导出，避免 C++ 名字修饰差异；
// 2. 边界上不传递 STL 容器与 C++ 异常，接口对象指针由创建方负责销毁；
// 3. 插件必须与宿主使用相同的 MSVC 工具集与同一运行时（/MD）；
// 4. 版本不匹配时宿主拒绝加载，不做兼容猜测。
namespace sesame
{
    // 宿主与插件共同遵守的接口版本，任何破坏性变更都必须递增
    constexpr int PLUGIN_API_VERSION = 8;

    // 插件必须导出的函数名，宿主按名称解析
    namespace plugin_entry
    {
        // 返回插件实现的接口版本
        constexpr const char* VERSION_FUNCTION = "SesamePluginApiVersion";

        // 返回插件静态描述的指针，描述对象由插件静态持有
        constexpr const char* MANIFEST_FUNCTION = "SesamePluginManifest";

        // 创建插件实例，参数为宿主上下文，返回 IPlugin 指针
        constexpr const char* CREATE_FUNCTION = "SesamePluginCreate";

        // 销毁插件实例，参数为 CreatePlugin 返回的指针
        constexpr const char* DESTROY_FUNCTION = "SesamePluginDestroy";
    }
}

// 插件实现侧使用的导出宏，宿主侧不需要
#if defined(SESAME_PLUGIN_EXPORTS)
#define SESAME_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#else
#define SESAME_PLUGIN_EXPORT extern "C" __declspec(dllimport)
#endif
