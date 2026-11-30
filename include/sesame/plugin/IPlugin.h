#pragma once

#include <string>

#include "sesame/plugin/IBotContext.h"

namespace sesame
{
    // 插件静态描述，由插件导出，宿主在创建实例前读取
    class PluginManifest
    {
    public:
        // 插件名称，必须稳定且全局唯一
        std::string name;

        // 插件版本，仅用于诊断输出
        std::string version;

        // 插件作者，便于问题定位
        std::string author;

        // 插件功能的一句话说明
        std::string description;
    };

    // 插件接口，所有插件必须实现，生命周期由宿主管理
    class IPlugin
    {
    public:
        // 虚析构，保证插件在宿主侧可安全释放
        virtual ~IPlugin() = default;

        // 返回静态描述，供宿主记录与冲突检测
        virtual const PluginManifest& GetManifest() const = 0;

        // 宿主装配完成后调用一次，插件在此注册工具与订阅
        virtual void OnLoad(IBotContext& context) = 0;

        // 宿主关闭前调用一次，插件在此释放外部资源
        virtual void OnUnload() = 0;
    };
}
