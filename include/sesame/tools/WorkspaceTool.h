#pragma once

#include "sesame/tools/ITool.h"

namespace sesame
{
    class WorkspaceTool final : public ITool
    {
    public:
        enum class Operation { List, Read, Write };

        explicit WorkspaceTool(Operation operation);
        const std::string& GetName() const override { return m_name; }
        const std::string& GetDescription() const override { return m_description; }
        const std::string& GetParametersJson() const override { return m_schema; }
        ToolResult Execute(const ToolContext& context, const std::string& arguments) override;

    private:
        Operation m_operation;
        std::string m_name;
        std::string m_description;
        std::string m_schema;
    };
}
