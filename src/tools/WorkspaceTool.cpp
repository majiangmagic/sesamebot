#include "sesame/tools/WorkspaceTool.h"
#include "sesame/storage/SessionWorkspace.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <stdexcept>

#include <nlohmann/json.hpp>
#include <windows.h>

namespace
{
    namespace fs = std::filesystem;
    using nlohmann::json;
    constexpr std::size_t kTextLimit = 64 * 1024;
    constexpr std::size_t kListLimit = 100;

    fs::path Resolve(const fs::path& root, const std::string& relative)
    {
        const auto path = fs::u8path(relative);
        if (path.has_root_name() || path.has_root_directory() || relative.size() > 512)
        {
            throw std::invalid_argument("请使用工作区内的相对路径");
        }
        auto current = root;
        for (const auto& part : path)
        {
            const auto name = part.wstring();
            if (name.empty() || name == L".")
            {
                continue;
            }
            if (name.back() == L'.' || name.back() == L' ' ||
                name.find_first_of(L":*?\"<>|") != std::wstring::npos ||
                std::any_of(name.begin(), name.end(), [](wchar_t ch) { return ch < 32; }))
            {
                throw std::invalid_argument("工作区路径含有无效的名称");
            }
            auto base = name.substr(0, name.find(L'.'));
            while (!base.empty() && base.back() == L' ')
            {
                base.pop_back();
            }
            std::transform(base.begin(), base.end(), base.begin(), [](wchar_t ch) -> wchar_t {
                return ch >= L'a' && ch <= L'z' ? static_cast<wchar_t>(ch - (L'a' - L'A')) : ch;
            });
            const bool numbered = base.size() == 4 &&
                (base.compare(0, 3, L"COM") == 0 || base.compare(0, 3, L"LPT") == 0) &&
                ((base[3] >= L'0' && base[3] <= L'9') ||
                 base[3] == L'¹' || base[3] == L'²' || base[3] == L'³');
            if (numbered || base == L"CON" || base == L"PRN" || base == L"AUX" ||
                base == L"NUL" || base == L"CONIN$" || base == L"CONOUT$")
            {
                throw std::invalid_argument("工作区路径含有 Windows 设备名");
            }
            current /= part;
            sesame::RejectWorkspaceReparsePoint(current);
        }
        return current;
    }

    json List(const fs::path& root, const fs::path& directory)
    {
        json entries = json::array();
        bool truncated = false;
        for (const auto& entry : fs::directory_iterator(directory))
        {
            const auto attributes = GetFileAttributesW(entry.path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
            {
                continue;
            }
            if (entries.size() == kListLimit)
            {
                truncated = true;
                break;
            }
            const bool folder = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            entries.push_back({{"path", entry.path().lexically_relative(root).generic_u8string()},
                               {"type", folder ? "directory" : "file"}});
        }
        return {{"workspace", root.u8string()}, {"entries", std::move(entries)}, {"truncated", truncated}};
    }

    json Read(const fs::path& path)
    {
        if (!fs::is_regular_file(path) || fs::file_size(path) > kTextLimit)
        {
            throw std::invalid_argument("只能读取不超过 64 KiB 的 UTF-8 文本文件");
        }
        std::ifstream file(path, std::ios::binary);
        std::string text(kTextLimit + 1, '\0');
        file.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<std::size_t>(file.gcount()));
        if (!file.eof() || text.size() > kTextLimit || text.find('\0') != std::string::npos)
        {
            throw std::invalid_argument("无法读取 UTF-8 文本文件");
        }
        return {{"text", std::move(text)}};
    }

    json Write(const fs::path& path, const std::string& text, bool overwrite)
    {
        if (text.size() > kTextLimit || text.find('\0') != std::string::npos)
        {
            throw std::invalid_argument("只能写入不超过 64 KiB 的 UTF-8 文本");
        }
        fs::create_directories(path.parent_path());

        wchar_t temp[MAX_PATH]{};
        if (!GetTempFileNameW(path.parent_path().c_str(), L"sbt", 0, temp))
        {
            throw std::runtime_error("无法创建临时文件");
        }
        std::ofstream file(fs::path(temp), std::ios::binary | std::ios::trunc);
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        file.close();
        const DWORD flags = overwrite ? MOVEFILE_REPLACE_EXISTING : 0;
        if (!file || !MoveFileExW(temp, path.c_str(), flags))
        {
            DeleteFileW(temp);
            throw std::runtime_error("无法保存文件；检查文件是否已存在或路径是否可写");
        }
        return {{"path", path.u8string()}, {"bytes", text.size()}};
    }
}

namespace sesame
{
    WorkspaceTool::WorkspaceTool(Operation operation) : m_operation(operation)
    {
        switch (operation)
        {
        case Operation::List:
            m_name = "workspace_list";
            m_description = "列出当前 QQ 会话工作区的文件。path 是相对目录，默认列根目录。";
            m_schema = R"({"type":"object","properties":{"path":{"type":"string"}}})";
            break;
        case Operation::Read:
            m_name = "workspace_read";
            m_description = "读取当前 QQ 会话工作区内的 UTF-8 文本。path 必须是相对路径。";
            m_schema = R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"]})";
            break;
        case Operation::Write:
            m_name = "workspace_write";
            m_description = "在当前 QQ 会话工作区保存 UTF-8 文本，默认创建新文件。用户要求覆盖时设置 overwrite=true。";
            m_schema = R"({"type":"object","properties":{"path":{"type":"string"},"text":{"type":"string"},"overwrite":{"type":"boolean","default":false}},"required":["path","text"]})";
            break;
        }
    }

    ToolResult WorkspaceTool::Execute(const ToolContext& context, const std::string& arguments)
    {
        try
        {
            const auto input = json::parse(arguments.empty() ? "{}" : arguments);
            const auto root = EnsureSessionWorkspace(context.GetTarget());
            const auto path = Resolve(root, input.value("path", std::string()));
            json output;
            switch (m_operation)
            {
            case Operation::List:
                output = List(root, path);
                break;
            case Operation::Read:
                output = Read(path);
                break;
            case Operation::Write:
                if (path == root)
                {
                    return ToolResult::Failure("请指定文件名");
                }
                output = Write(path, input.at("text").get<std::string>(),
                               input.value("overwrite", false));
                break;
            }
            return ToolResult::Success(output.dump());
        }
        catch (const std::exception& ex)
        {
            return ToolResult::Failure(ex.what());
        }
    }
}

