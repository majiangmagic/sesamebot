# SesameBot 插件开发指南

## 1. 插件是什么

插件是一个 `.dll`，宿主在启动时从插件目录加载它。插件可以：

- 向模型注册工具（模型自己决定何时调用）
- 通过宿主日志器输出日志

插件**不能**直接访问宿主内部：WebSocket、HTTP 客户端、数据库、其他插件对象。所有能力都经由 `IBotContext` 暴露。

## 2. 最小插件

```cpp
#include "sesame/plugin/PluginAbi.h"
#include "sesame/tools/ITool.h"

namespace {
    // 工具实现：只需四个纯虚函数
    class MyTool final : public sesame::ITool {
    public:
        // 构造时初始化名称、描述、参数 Schema
        MyTool() {
            m_name = "my_tool";
            m_description =
                "One line about what this does.\n"
                "Use this ONLY when ...\n"
                "Args:\n"
                "    text(string): what it means";
            m_parametersJson = R"({"type":"object","properties":{"text":{"type":"string"}},"required":["text"]})";
        }
        // 返回工具名
        const std::string& GetName() const override { return m_name; }
        // 返回面向模型的描述
        const std::string& GetDescription() const override { return m_description; }
        // 返回参数 Schema
        const std::string& GetParametersJson() const override { return m_parametersJson; }
        // 执行工具
        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override {
            (void)context; (void)argumentsJson;
            return sesame::ToolResult::Success("done");
        }
    private:
        // 成员声明
        std::string m_name, m_description, m_parametersJson;
    };

    // 插件实现
    class MyPlugin final : public sesame::IPlugin {
    public:
        // 返回静态描述
        const sesame::PluginManifest& GetManifest() const override { return m_manifest; }
        // 加载时注册工具
        void OnLoad(sesame::IBotContext& context) override { context.RegisterTool(&m_tool); }
        // 卸载时清理
        void OnUnload() override {}
    private:
        // 成员声明
        sesame::PluginManifest m_manifest;
        MyTool m_tool;
    };
}

// 导出：接口版本
SESAME_PLUGIN_EXPORT int SesamePluginApiVersion() { return sesame::PLUGIN_API_VERSION; }
// 导出：静态描述
SESAME_PLUGIN_EXPORT const sesame::PluginManifest* SesamePluginManifest() {
    static const sesame::PluginManifest m = []{ sesame::PluginManifest v; v.name = "my_plugin"; return v; }();
    return &m;
}
// 导出：创建实例
SESAME_PLUGIN_EXPORT sesame::IPlugin* SesamePluginCreate(sesame::IBotContext*) { return new MyPlugin(); }
// 导出：销毁实例
SESAME_PLUGIN_EXPORT void SesamePluginDestroy(sesame::IPlugin* p) { delete p; }
```

## 3. 构建

```cmake
add_library(my-plugin SHARED my_plugin.cpp)
target_compile_definitions(my-plugin PRIVATE SESAME_PLUGIN_EXPORTS)
target_include_directories(my-plugin PRIVATE "<sesamebot>/include")
set_target_properties(my-plugin PROPERTIES
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "<sesamebot>/build/bin/plugins")
```

**不要链接 `sesame-core`。** 插件只依赖头文件；所有共享基类都是头内联的，这样避免跨 DLL 的 CRT 状态不一致。

## 4. 硬约束

| 约束 | 原因 |
|---|---|
| 必须与宿主使用**同一 MSVC 工具集**和**相同的运行时（/MD）** | C++ 类 ABI 不跨编译器兼容 |
| 四个导出函数缺一不可 | 宿主按名称解析，缺一个就拒绝加载 |
| `PLUGIN_API_VERSION` 必须与宿主一致 | 版本不匹配直接拒绝，不做兼容猜测 |
| 边界上不传递 STL 容器、不抛异常 | 异常会被宿主捕获并记为插件错误 |
| 工具的生命周期由插件管理 | 宿主只持有裸指针，卸载时先注销再销毁 |

## 5. 工具描述就是提示词

模型的调用准确率几乎完全取决于 `GetDescription()` 的写法：

- 第一句说清**做什么**
- 第二句说清**什么时候该用、什么时候不要用**（对 "ONLY" 这类词更敏感）
- `Args:` 逐参数说明含义与取值
- 返回值是**给模型的下一轮指令或数据**，不是给用户看的话

## 6. 让模型知道工具存在：每轮提示

只注册工具不够，模型在长工具列表里未必会想到某个能力。原版靠「每轮提示」解决，这里同样支持两种：

```cpp
// 静态提示：加载时登记一句，之后每轮注入到系统提示的「可用能力提示」段
context.RegisterPromptHint("能 @ 人：mention(qq, text)，一句话就够，别刷屏");

// 动态提示：每轮按上下文现算，返回空串表示本轮不注入
context.RegisterDynamicHint(
    "memory.speaker",
    [this](const sesame::ToolContext& toolContext) -> std::string {
        const std::int64_t sender = toolContext.GetSenderNumber();
        // 查档案，拼一行「当前发言者是谁、跟它什么关系」返回
        return hint;
    });
```

`ToolContext` 提供 `GetTarget()`、`GetSenderNumber()`、`GetSelfNumber()`、`GetReplyToMessageId()`，够拼出「这一轮是谁在说话」。

## 7. 插件可用的宿主能力

| 方法 | 用途 |
|---|---|
| `RegisterTool(ITool*)` | 注册工具 |
| `RegisterPromptHint(hint)` | 静态每轮提示 |
| `RegisterDynamicHint(name, factory)` | 动态每轮提示 |
| `CallAction(action, paramsJson)` | 调 OneBot 动作，返回 data 段 JSON |
| `GetLastActionError()` | 上一次动作失败原因 |
| `IsProtocolConnected()` | 协议端是否在线 |
| `GetScheduler()` | 注册定时任务（`ScheduleInterval` / `ScheduleOnce` / `Cancel`） |
| `GetHttpClient()` | GET / POST JSON / 取二进制 |
| `DescribeImage(url, prompt)` | 用视觉模型看图 |
| `Chat(system, user)` | 用主模型做一次纯文本问答（摘要、改写） |
| `LoadRecentTurns(sessionId, limit)` | 读会话历史 JSON |
| `ListSessionIds(limit)` | 最近活跃会话 |
| `GetLogger()` | 日志器 |

工具结果要附带图片给模型看时，用 `ToolResult::AddImageUrl("data:image/jpeg;base64,...")`；宿主会把它作为单独一条 user 消息插入（`tool` 角色按协议只能放文本）。

## 8. 调试

```powershell
# 只看插件相关日志
.\sesamebot.exe | Select-String 'plugin|tool'

# 打开全量日志
$env:SESAME_LOG_LEVEL='Debug'
```

卸载顺序（宿主保证）：注销工具 → `OnUnload()` → `SesamePluginDestroy` → `FreeLibrary`。因此 `OnUnload` 里不能再假设工具还能被模型调用。
