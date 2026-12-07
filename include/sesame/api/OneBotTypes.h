#pragma once

#include <cstdint>
#include <string>

#include "sesame/api/InboundEvent.h"

namespace sesame
{
    // OneBot v11 动作请求，封装 action 名、参数与回显标识
    class ActionRequest
    {
    public:
        // 默认构造表示空请求
        ActionRequest() = default;

        // 以动作名与参数 JSON 文本构造请求
        ActionRequest(std::string action, std::string paramsJson);

        // 返回动作名，例如 send_group_msg
        const std::string& GetAction() const;

        // 返回参数 JSON 文本
        const std::string& GetParams() const;

        // 设置回显标识，用于匹配响应
        void SetEcho(const std::string& echo);

        // 返回回显标识
        const std::string& GetEcho() const;

    private:
        // 动作名
        std::string m_action;

        // 参数 JSON 文本
        std::string m_params;

        // 回显标识
        std::string m_echo;
    };

    // OneBot v11 动作响应，保留原始 JSON 以便上层自行解析
    class ActionResponse
    {
    public:
        // 默认构造表示未收到响应
        ActionResponse() = default;

        // 以成功标志、状态码与数据文本构造响应
        ActionResponse(bool succeeded, std::int32_t statusCode, std::string dataJson);

        // 返回是否成功
        bool IsSucceeded() const;

        // 返回状态码，失败时为错误码
        std::int32_t GetStatusCode() const;

        // 返回数据 JSON 文本
        const std::string& GetData() const;

        // 返回失败原因，成功时为空
        const std::string& GetFailureReason() const;

        // 设置失败原因
        void SetFailureReason(const std::string& reason);

    private:
        // 是否成功
        bool m_succeeded = false;

        // 状态码
        std::int32_t m_statusCode = 0;

        // 数据 JSON 文本
        std::string m_data;

        // 失败原因
        std::string m_failureReason;
    };

}
