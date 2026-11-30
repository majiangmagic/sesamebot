#pragma once

#include <map>
#include <string>
#include <vector>

namespace sesame
{
    // 一个 MCP 服务器的启动配置
    class McpServerConfig
    {
    public:
        // 把环境变量里的 JSON 数组文本解析成配置列表，解析失败返回空并写失败原因
        static std::vector<McpServerConfig> ParseList(const std::string& jsonText,
                                                      std::string& failureReason);

        // 服务器标识，只用于日志与默认前缀
        std::string name;

        // 子进程命令行，交给 CreateProcessW 原样使用
        std::string command;

        // 子进程工作目录，空表示继承宿主
        std::string workingDirectory;

        // 工具名前缀，空表示用服务器名加下划线
        std::string prefix;

        // 注册时跳过的远端工具名
        std::vector<std::string> skipTools;

        // 按远端工具名保存由宿主填入会话工作区的参数名。
        std::map<std::string, std::vector<std::string>> workspaceArguments;

        // 单次调用超时秒数
        int timeoutSeconds = 120;

        // 是否启用，便于临时屏蔽但保留配置
        bool enabled = true;
    };
}
