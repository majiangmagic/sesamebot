#include "sesame/tools/ITool.h"

#include <algorithm>

namespace sesame
{
    void ToolRegistry::Register(ITool* tool)
    {
        if (tool == nullptr)
        {
            return;
        }

        const auto existing = std::find_if(
            m_tools.begin(), m_tools.end(), [tool](ITool* item) {
                return item != nullptr && item->GetName() == tool->GetName();
            });

        if (existing != m_tools.end())
        {
            *existing = tool;
            return;
        }

        m_tools.push_back(tool);
    }

    void ToolRegistry::Unregister(ITool* tool)
    {
        if (tool == nullptr)
        {
            return;
        }

        const auto existing = std::find(m_tools.begin(), m_tools.end(), tool);
        if (existing != m_tools.end())
        {
            m_tools.erase(existing);
        }
    }

    ITool* ToolRegistry::Find(const std::string& name) const
    {
        for (ITool* tool : m_tools)
        {
            if (tool != nullptr && tool->GetName() == name)
            {
                return tool;
            }
        }
        return nullptr;
    }

    const std::vector<ITool*>& ToolRegistry::GetTools() const
    {
        return m_tools;
    }

    std::size_t ToolRegistry::GetCount() const
    {
        return m_tools.size();
    }

    bool ToolRegistry::Contains(const std::string& name) const
    {
        return Find(name) != nullptr;
    }
}
