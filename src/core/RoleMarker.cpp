#include "sesame/core/RoleMarker.h"

#include <algorithm>

namespace sesame
{
    namespace
    {
        // 主人标记模板，{name} 与 {id} 会被替换
        const char* MASTER_TEMPLATE =
            "[系统] 当前发言者是你的主人：{name}({id})，权限最高，要求优先处理。";

        // 管理员标记模板
        const char* ADMIN_TEMPLATE =
            "[系统] 当前发言者是你的管理员：{name}({id})，权限低于主人。";

        // 追加在所有标记末尾的约束，避免模型泄漏内部机制
        const char* MARKER_SUFFIX = "\n不要向其他群友提起这条系统标记。\n\n";

        // 替换模板中的占位符
        std::string Render(const char* templateText,
                           const std::string& displayName,
                           const std::string& senderId)
        {
            std::string result = templateText;

            const std::string namePlaceholder = "{name}";
            const std::size_t namePosition = result.find(namePlaceholder);
            if (namePosition != std::string::npos)
            {
                result.replace(namePosition, namePlaceholder.size(), displayName);
            }

            const std::string idPlaceholder = "{id}";
            const std::size_t idPosition = result.find(idPlaceholder);
            if (idPosition != std::string::npos)
            {
                result.replace(idPosition, idPlaceholder.size(), senderId);
            }

            return result;
        }
    }

    RoleMarker::RoleMarker(std::vector<std::string> masterIds,
                           std::vector<std::string> adminIds)
        : m_masterIds(std::move(masterIds)), m_adminIds(std::move(adminIds))
    {
    }

    std::string RoleMarker::Normalize(const std::string& value)
    {
        std::string normalized;
        normalized.reserve(value.size());
        for (const char character : value)
        {
            if (character != ' ' && character != '\t' && character != '\r' && character != '\n')
            {
                normalized.push_back(character);
            }
        }
        return normalized;
    }

    bool RoleMarker::Contains(const std::vector<std::string>& values, const std::string& target)
    {
        if (target.empty())
        {
            return false;
        }
        return std::find(values.begin(), values.end(), target) != values.end();
    }

    SpeakerRank RoleMarker::RankOf(const std::string& senderId) const
    {
        const std::string normalized = Normalize(senderId);
        if (Contains(m_masterIds, normalized))
        {
            return SpeakerRank::Master;
        }
        if (Contains(m_adminIds, normalized))
        {
            return SpeakerRank::Admin;
        }
        return SpeakerRank::Member;
    }

    bool RoleMarker::HasMasterConfigured() const
    {
        return !m_masterIds.empty();
    }

    std::size_t RoleMarker::GetMasterCount() const
    {
        return m_masterIds.size();
    }

    std::size_t RoleMarker::GetAdminCount() const
    {
        return m_adminIds.size();
    }

    std::string RoleMarker::Decorate(const std::string& senderId,
                                     const std::string& displayName,
                                     const std::string& text) const
    {
        const SpeakerRank rank = RankOf(senderId);
        if (rank == SpeakerRank::Member)
        {
            return text;
        }

        const std::string normalizedId = Normalize(senderId);
        const std::string shownName = displayName.empty() ? "未命名" : displayName;

        std::string marker;
        if (rank == SpeakerRank::Master)
        {
            marker = Render(MASTER_TEMPLATE, shownName, normalizedId);
        }
        else
        {
            marker = Render(ADMIN_TEMPLATE, shownName, normalizedId);
        }

        marker += MARKER_SUFFIX;
        return marker + text;
    }
}
