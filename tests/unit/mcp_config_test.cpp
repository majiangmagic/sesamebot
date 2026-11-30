// 离线单元测试：SESAME_MCP_SERVERS 的解析
// 不联网、不起进程，只覆盖配置形状与缺省值。

#include <iostream>
#include <string>
#include <vector>

#include "sesame/mcp/McpServerConfig.h"
#include "sesame/mcp/McpSession.h"

namespace
{
    // 断言辅助：失败时打印并记一次失败
    int g_failures = 0;

    // 打印通过
    void Pass(const std::string& name)
    {
        std::cout << "PASS: " << name << "\n";
    }

    // 打印失败
    void Fail(const std::string& name, const std::string& detail)
    {
        std::cout << "FAIL: " << name << " (" << detail << ")\n";
        ++g_failures;
    }

    // 布尔断言
    void Expect(const std::string& name, bool condition, const std::string& detail)
    {
        if (condition)
        {
            Pass(name);
            return;
        }
        Fail(name, detail);
    }

    // 文本相等断言
    void ExpectEqual(const std::string& name, const std::string& actual,
                     const std::string& expected)
    {
        if (actual == expected)
        {
            Pass(name);
            return;
        }
        Fail(name, "expected '" + expected + "', got '" + actual + "'");
    }

    // 数字相等断言
    void ExpectNumber(const std::string& name, long long actual, long long expected)
    {
        if (actual == expected)
        {
            Pass(name);
            return;
        }
        Fail(name, "expected " + std::to_string(expected) + ", got " + std::to_string(actual));
    }

    // 覆盖两个服务器、前缀、跳过表与超时的完整解析
    void TestFullList()
    {
        const std::string text = R"json([
            {
                "name": "bili",
                "command": "\"C:\\local-mcp\\polylens-bilibili-mcp\\.venv\\Scripts\\python.exe\" -m polylens_bilibili --transport stdio",
                "cwd": "C:\\local-mcp\\polylens-bilibili-mcp",
                "skip": ["get_version", "logout"],
                "timeoutSeconds": 240
            },
            {
                "name": "ytdlp",
                "command": "node index.mjs",
                "prefix": "yt_",
                "enabled": false
            }
        ])json";

        std::string failure;
        const std::vector<sesame::McpServerConfig> servers =
            sesame::McpServerConfig::ParseList(text, failure);
        ExpectEqual("full list: no failure", failure, "");
        ExpectNumber("full list: server count", static_cast<long long>(servers.size()), 2);
        if (servers.size() != 2)
        {
            return;
        }

        ExpectEqual("first: name", servers[0].name, "bili");
        ExpectEqual("first: cwd", servers[0].workingDirectory,
                    "C:\\local-mcp\\polylens-bilibili-mcp");
        ExpectNumber("first: skip size", static_cast<long long>(servers[0].skipTools.size()), 2);
        ExpectNumber("first: timeout", servers[0].timeoutSeconds, 240);
        Expect("first: enabled default", servers[0].enabled, "enabled should default to true");
        ExpectEqual("first: prefix default empty", servers[0].prefix, "");

        ExpectEqual("second: prefix", servers[1].prefix, "yt_");
        Expect("second: disabled", !servers[1].enabled, "enabled false should be kept");
        ExpectNumber("second: timeout default", servers[1].timeoutSeconds, 120);
    }

    // 空输入应该得到空列表且不报错
    void TestEmpty()
    {
        std::string failure;
        const std::vector<sesame::McpServerConfig> servers =
            sesame::McpServerConfig::ParseList("", failure);
        ExpectNumber("empty text: count", static_cast<long long>(servers.size()), 0);
        ExpectEqual("empty text: no failure", failure, "");
    }

    // 坏 JSON 要给出失败原因而不是抛异常
    void TestInvalidJson()
    {
        std::string failure;
        const std::vector<sesame::McpServerConfig> servers =
            sesame::McpServerConfig::ParseList("[{", failure);
        ExpectNumber("bad json: count", static_cast<long long>(servers.size()), 0);
        Expect("bad json: reason reported", !failure.empty(), "failure reason should not be empty");
    }

    // 不是数组也要报错
    void TestNotArray()
    {
        std::string failure;
        const std::vector<sesame::McpServerConfig> servers =
            sesame::McpServerConfig::ParseList(R"({"name":"x","command":"y"})", failure);
        ExpectNumber("object root: count", static_cast<long long>(servers.size()), 0);
        Expect("object root: reason reported", !failure.empty(), "failure reason should not be empty");
    }

    // 缺 command 的条目要被跳过，缺 name 的要有兜底名
    void TestMissingFields()
    {
        std::string failure;
        const std::vector<sesame::McpServerConfig> servers = sesame::McpServerConfig::ParseList(
            R"([{"name":"no-command"},{"command":"node x.mjs"}])", failure);
        ExpectNumber("missing fields: count", static_cast<long long>(servers.size()), 1);
        if (servers.size() == 1)
        {
            ExpectEqual("missing fields: fallback name", servers[0].name, "server2");
        }
    }

    void TestHostArguments()
    {
        std::string failure;
        const auto servers = sesame::McpServerConfig::ParseList(R"([
            {"name":"valid","command":"node server.mjs","hostArguments":{"download":{"dir":"sessionWorkspace"}}},
            {"name":"invalid","command":"node other.mjs","hostArguments":{"download":{"dir":"unknown"}}}
        ])", failure);

        ExpectNumber("host arguments: invalid server skipped", servers.size(), 1);
        Expect("host arguments: invalid binding reported",
               failure.find("server invalid") != std::string::npos &&
               failure.find("'dir'") != std::string::npos, failure);
        if (servers.size() != 1)
        {
            return;
        }
        const auto binding = servers[0].workspaceArguments.find("download");
        if (binding == servers[0].workspaceArguments.end())
        {
            Fail("host arguments: download binding", "missing binding");
            return;
        }

        sesame::McpToolDescriptor tool;
        tool.name = "download";
        tool.parametersJson = R"({"type":"object","properties":{"dir":{"type":"string"},"url":{"type":"string"}},"required":["dir","url"]})";
        const std::string schema = tool.BuildModelParameters(binding->second, failure);
        Expect("host arguments: hidden from model",
               schema.find("\"dir\"") == std::string::npos &&
               schema.find("\"required\":[\"url\"]") != std::string::npos, schema);

        tool.parametersJson = R"({"type":"object","properties":{"dir":{"type":"number"}}})";
        const std::string invalidSchema = tool.BuildModelParameters(binding->second, failure);
        Expect("host arguments: incompatible parameter rejected", invalidSchema.empty() &&
               failure.find("'dir'") != std::string::npos, failure);
    }
}

int main()
{
    TestFullList();
    TestEmpty();
    TestInvalidJson();
    TestNotArray();
    TestMissingFields();
    TestHostArguments();

    std::cout << "---- failures: " << g_failures << " ----\n";
    return g_failures == 0 ? 0 : 1;
}
