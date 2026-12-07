#include "sesame/api/OneBotTypes.h"

namespace sesame
{
    ActionRequest::ActionRequest(std::string action, std::string paramsJson)
        : m_action(std::move(action)), m_params(std::move(paramsJson))
    {
    }

    const std::string& ActionRequest::GetAction() const
    {
        return m_action;
    }

    const std::string& ActionRequest::GetParams() const
    {
        return m_params;
    }

    void ActionRequest::SetEcho(const std::string& echo)
    {
        m_echo = echo;
    }

    const std::string& ActionRequest::GetEcho() const
    {
        return m_echo;
    }

    ActionResponse::ActionResponse(bool succeeded, std::int32_t statusCode, std::string dataJson)
        : m_succeeded(succeeded), m_statusCode(statusCode), m_data(std::move(dataJson))
    {
    }

    bool ActionResponse::IsSucceeded() const
    {
        return m_succeeded;
    }

    std::int32_t ActionResponse::GetStatusCode() const
    {
        return m_statusCode;
    }

    const std::string& ActionResponse::GetData() const
    {
        return m_data;
    }

    const std::string& ActionResponse::GetFailureReason() const
    {
        return m_failureReason;
    }

    void ActionResponse::SetFailureReason(const std::string& reason)
    {
        m_failureReason = reason;
    }
}
