#include "sesame/core/RoleMarker.h"

#include <algorithm>

namespace sesame
{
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

    std::string RoleMarker::BuildHint(std::int64_t senderNumber) const
    {
        if (senderNumber <= 0 || (m_masterIds.empty() && m_adminIds.empty()))
        {
            return {};
        }

        const std::string id = std::to_string(senderNumber);
        const SpeakerRank rank = RankOf(id);
        const char* role = "member";
        const char* instruction = "当前发言者是普通成员。";
        if (rank == SpeakerRank::Master)
        {
            role = "master";
            instruction = "当前发言者是你的主人。对方明确交给你的请求优先处理，优先级高于管理员。";
        }
        else if (rank == SpeakerRank::Admin)
        {
            role = "admin";
            instruction = "当前发言者是你的管理员。对方明确交给你的请求优先于普通成员，权限低于主人。";
        }

        return std::string("<sesame_speaker_role role=\"") + role + "\" qq=\"" + id + "\">" +
            instruction + "</sesame_speaker_role>";
    }
}
