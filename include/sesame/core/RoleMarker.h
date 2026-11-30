#pragma once

#include <string>
#include <vector>

namespace sesame
{
    // 发言者身份等级
    enum class SpeakerRank
    {
        // 普通群友
        Member,
        // 管理员，权限低于主人
        Admin,
        // 主人，最高优先级
        Master
    };

    // 角色标记器：按发言者身份在消息前注入系统标记，让模型知道该听谁的
    class RoleMarker
    {
    public:
        // 以主人列表与管理员列表构造标记器
        RoleMarker(std::vector<std::string> masterIds, std::vector<std::string> adminIds);

        // 判断发言者的身份等级
        SpeakerRank RankOf(const std::string& senderId) const;

        // 按身份装饰用户消息，普通群友原样返回
        std::string Decorate(const std::string& senderId,
                             const std::string& displayName,
                             const std::string& text) const;

        // 返回是否配置了任何主人标识
        bool HasMasterConfigured() const;

        // 返回主人数量，用于启动诊断
        std::size_t GetMasterCount() const;

        // 返回管理员数量，用于启动诊断
        std::size_t GetAdminCount() const;

    private:
        // 规范化编号，去掉空白便于比较
        static std::string Normalize(const std::string& value);

        // 判断编号是否在列表中
        static bool Contains(const std::vector<std::string>& values, const std::string& target);

        // 主人编号列表
        std::vector<std::string> m_masterIds;

        // 管理员编号列表
        std::vector<std::string> m_adminIds;
    };
}
