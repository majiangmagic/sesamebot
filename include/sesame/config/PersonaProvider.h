#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace sesame
{
    // 一张角色卡的基本信息
    class PersonaCardInfo
    {
    public:
        // 卡片名称，取文件名（不含扩展名）
        std::string name;

        // 卡片文件路径
        std::filesystem::path path;

        // 正文字节数
        std::uintmax_t sizeBytes = 0;

        // 最后修改时间，用于判断是否需要重新加载
        std::filesystem::file_time_type modifiedAt;
    };

    // 人设提供者：从角色卡目录加载人设正文，支持列出、切换与热重载
    class PersonaProvider
    {
    public:
        // 以角色卡目录、期望的卡片名与回退文本构造提供者
        PersonaProvider(std::string directory, std::string preferredName, std::string fallbackText);

        // 加载人设：按期望名字查找，找不到时退回目录中第一张有效卡片
        bool Load();

        // 重新加载：文件被外部编辑后调用，失败时保留当前内容
        bool Reload();

        // 返回当前生效的人设正文
        const std::string& GetText() const;

        // 返回当前生效的卡片名，回退文本时为空
        const std::string& GetActiveName() const;

        // 返回是否成功从文件加载
        bool IsLoadedFromFile() const;

        // 返回来源路径，便于日志诊断
        std::string GetSourcePath() const;

        // 返回加载失败原因，成功时为空
        const std::string& GetFailureReason() const;

        // 列出目录下全部角色卡，按名称排序
        std::vector<PersonaCardInfo> ListCards() const;

        // 切换角色卡，成功返回 true 并更新正文
        bool SwitchTo(const std::string& name);

        // 读取指定卡片的全文，不存在返回 false
        bool ReadCard(const std::string& name, std::string& content) const;

        // 写入指定卡片的全文，成功返回 true；error 带回失败原因
        bool WriteCard(const std::string& name,
                       const std::string& content,
                       std::string& error);

        // 新建一张卡片，已存在时返回 false
        bool CreateCard(const std::string& name,
                        const std::string& content,
                        std::string& error);

        // 删除一张卡片，当前启用的卡片不允许删除
        bool DeleteCard(const std::string& name, std::string& error);

        // 返回角色卡目录
        const std::string& GetDirectory() const;

    private:
        // 把卡片名解析成文件路径，非法名字返回空路径
        std::filesystem::path ResolveCardPath(const std::string& name) const;

        // 从文件读取正文，失败返回空串并记录原因
        std::string ReadCardFile(const std::filesystem::path& path, std::string& failureReason) const;

        // 角色卡目录
        std::string m_directory;

        // 期望的卡片名
        std::string m_preferredName;

        // 当前生效的卡片名
        std::string m_activeName;

        // 回退人设正文
        std::string m_fallbackText;

        // 当前生效的人设正文
        std::string m_text;

        // 是否成功从文件加载
        bool m_loadedFromFile = false;

        // 加载失败原因
        std::string m_failureReason;
    };
}
