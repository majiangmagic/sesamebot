#include "sesame/config/PersonaProvider.h"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace sesame
{
    namespace
    {
        // 角色卡支持的扩展名
        bool IsCardFile(const std::filesystem::path& path)
        {
            const std::string extension = path.extension().u8string();
            return extension == ".md" || extension == ".txt";
        }
    }

    PersonaProvider::PersonaProvider(std::string directory,
                                     std::string preferredName,
                                     std::string fallbackText)
        : m_directory(std::move(directory)),
          m_preferredName(std::move(preferredName)),
          m_fallbackText(std::move(fallbackText))
    {
    }

    const std::string& PersonaProvider::GetText() const
    {
        return m_text;
    }

    const std::string& PersonaProvider::GetActiveName() const
    {
        return m_activeName;
    }

    bool PersonaProvider::IsLoadedFromFile() const
    {
        return m_loadedFromFile;
    }

    std::string PersonaProvider::GetSourcePath() const
    {
        if (!m_loadedFromFile || m_activeName.empty())
        {
            return std::string();
        }
        return ResolveCardPath(m_activeName).u8string();
    }

    const std::string& PersonaProvider::GetFailureReason() const
    {
        return m_failureReason;
    }

    const std::string& PersonaProvider::GetDirectory() const
    {
        return m_directory;
    }

    std::filesystem::path PersonaProvider::ResolveCardPath(const std::string& name) const
    {
        if (name.empty())
        {
            return std::filesystem::path();
        }

        // 拒绝路径穿越，卡片名只允许是目录下的文件名
        if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
            name.find("..") != std::string::npos)
        {
            return std::filesystem::path();
        }

        // 名字是 UTF-8，必须用 u8path 构造，否则中文会被当成 ANSI 解释并抛异常
        const std::filesystem::path base = std::filesystem::u8path(m_directory);
        std::error_code code;

        std::filesystem::path candidate = base / std::filesystem::u8path(name + ".md");
        if (std::filesystem::exists(candidate, code))
        {
            return candidate;
        }

        candidate = base / std::filesystem::u8path(name + ".txt");
        if (std::filesystem::exists(candidate, code))
        {
            return candidate;
        }

        return std::filesystem::path();
    }

    std::string PersonaProvider::ReadCardFile(const std::filesystem::path& path,
                                              std::string& failureReason) const
    {
        std::ifstream stream(path, std::ios::binary);        if (!stream.is_open())
        {
            failureReason = "cannot open persona card: " + path.u8string();
            return std::string();
        }

        std::ostringstream buffer;
        buffer << stream.rdbuf();
        std::string text = buffer.str();

        // 去掉 UTF-8 BOM，避免正文开头出现不可见字符
        if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
            static_cast<unsigned char>(text[1]) == 0xBB &&
            static_cast<unsigned char>(text[2]) == 0xBF)
        {
            text.erase(0, 3);
        }

        // 统一换行，避免 CRLF 混进提示词
        std::string normalized;
        normalized.reserve(text.size());
        for (std::size_t index = 0; index < text.size(); ++index)
        {
            if (text[index] == '\r')
            {
                if (index + 1 < text.size() && text[index + 1] == '\n')
                {
                    continue;
                }
                normalized.push_back('\n');
            }
            else
            {
                normalized.push_back(text[index]);
            }
        }

        // 去掉首尾空白，空卡片视为无效
        const std::size_t first = normalized.find_first_not_of(" \t\n");
        if (first == std::string::npos)
        {
            failureReason = "persona card is empty: " + path.u8string();
            return std::string();
        }
        const std::size_t last = normalized.find_last_not_of(" \t\n");
        return normalized.substr(first, last - first + 1);
    }

    std::vector<PersonaCardInfo> PersonaProvider::ListCards() const
    {
        std::vector<PersonaCardInfo> cards;

        std::error_code code;
        if (!std::filesystem::is_directory(std::filesystem::u8path(m_directory), code))
        {
            return cards;
        }

        for (const auto& entry :
             std::filesystem::directory_iterator(std::filesystem::u8path(m_directory), code))
        {
            if (!entry.is_regular_file())
            {
                continue;
            }
            if (!IsCardFile(entry.path()))
            {
                continue;
            }

            PersonaCardInfo info;
            info.name = entry.path().stem().u8string();
            info.path = entry.path();
            info.sizeBytes = entry.file_size(code);
            info.modifiedAt = entry.last_write_time(code);
            cards.push_back(info);
        }

        std::sort(cards.begin(), cards.end(),
                  [](const PersonaCardInfo& left, const PersonaCardInfo& right) {
                      return left.name < right.name;
                  });
        return cards;
    }

    bool PersonaProvider::Load()
    {
        m_failureReason.clear();

        // 先按期望名字查找
        if (!m_preferredName.empty())
        {
            if (SwitchTo(m_preferredName))
            {
                return true;
            }
        }

        // 期望名字不可用时退回目录里第一张有效卡片
        const std::vector<PersonaCardInfo> cards = ListCards();
        for (const PersonaCardInfo& card : cards)
        {
            if (SwitchTo(card.name))
            {
                if (!m_preferredName.empty())
                {
                    m_failureReason = "preferred persona '" + m_preferredName +
                                      "' not found, fell back to '" + card.name + "'";
                }
                return true;
            }
        }

        // 没有任何可用卡片时使用回退文本
        m_text = m_fallbackText;
        m_activeName.clear();
        m_loadedFromFile = false;
        if (m_failureReason.empty())
        {
            m_failureReason = "no persona card found in " + m_directory;
        }
        return false;
    }

    bool PersonaProvider::Reload()
    {
        if (m_activeName.empty())
        {
            return Load();
        }

        std::string failureReason;
        const std::filesystem::path path = ResolveCardPath(m_activeName);
        if (path.empty())
        {
            // 卡片被删除时重新扫描，尽量保持可用
            return Load();
        }

        const std::string text = ReadCardFile(path, failureReason);
        if (text.empty())
        {
            m_failureReason = failureReason;
            return false;
        }

        m_text = text;
        m_loadedFromFile = true;
        m_failureReason.clear();
        return true;
    }

    bool PersonaProvider::SwitchTo(const std::string& name)
    {
        const std::filesystem::path path = ResolveCardPath(name);
        if (path.empty())
        {
            return false;
        }

        std::string failureReason;
        const std::string text = ReadCardFile(path, failureReason);
        if (text.empty())
        {
            m_failureReason = failureReason;
            return false;
        }

        m_text = text;
        m_activeName = name;
        m_loadedFromFile = true;
        m_failureReason.clear();
        return true;
    }

    bool PersonaProvider::ReadCard(const std::string& name, std::string& content) const
    {
        const std::filesystem::path path = ResolveCardPath(name);
        if (path.empty())
        {
            return false;
        }

        std::string failureReason;
        const std::string text = ReadCardFile(path, failureReason);
        if (text.empty())
        {
            return false;
        }

        content = text;
        return true;
    }

    bool PersonaProvider::WriteCard(const std::string& name,
                                    const std::string& content,
                                    std::string& error)
    {
        const std::filesystem::path path = ResolveCardPath(name);
        if (path.empty())
        {
            error = "角色卡不存在: " + name;
            return false;
        }

        if (content.empty())
        {
            error = "内容不能为空";
            return false;
        }

        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        if (!stream.is_open())
        {
            error = "无法写入: " + path.u8string();
            return false;
        }

        stream << content;
        stream.flush();
        if (!stream.good())
        {
            error = "写入失败: " + path.u8string();
            return false;
        }

        // 改的正好是当前生效的卡片时，立刻把它读进内存，避免重启才生效
        if (name == m_activeName)
        {
            std::string failureReason;
            const std::string reloaded = ReadCardFile(path, failureReason);
            if (!reloaded.empty())
            {
                m_text = reloaded;
            }
        }
        return true;
    }

    bool PersonaProvider::CreateCard(const std::string& name,
                                     const std::string& content,
                                     std::string& error)
    {
        if (name.empty())
        {
            error = "名字不能为空";
            return false;
        }
        if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
            name.find("..") != std::string::npos)
        {
            error = "名字不能包含路径分隔符";
            return false;
        }
        if (content.empty())
        {
            error = "内容不能为空";
            return false;
        }
        if (!ResolveCardPath(name).empty())
        {
            error = "同名角色卡已存在";
            return false;
        }

        std::error_code code;
        std::filesystem::create_directories(std::filesystem::u8path(m_directory), code);
        const std::filesystem::path path =
            std::filesystem::u8path(m_directory) / std::filesystem::u8path(name + ".md");

        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        if (!stream.is_open())
        {
            error = "无法创建: " + path.u8string();
            return false;
        }
        stream << content;
        stream.flush();
        return stream.good();
    }

    bool PersonaProvider::DeleteCard(const std::string& name, std::string& error)
    {
        if (name == m_activeName)
        {
            error = "不能删除当前启用的角色卡，先切换到别的卡";
            return false;
        }

        const std::filesystem::path path = ResolveCardPath(name);
        if (path.empty())
        {
            error = "角色卡不存在: " + name;
            return false;
        }

        std::error_code code;
        std::filesystem::remove(path, code);
        if (code)
        {
            error = "删除失败: " + code.message();
            return false;
        }
        return true;
    }
}
