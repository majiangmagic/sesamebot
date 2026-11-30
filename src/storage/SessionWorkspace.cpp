#include "sesame/storage/SessionWorkspace.h"

#include <stdexcept>

#include <windows.h>

namespace sesame
{
    void RejectWorkspaceReparsePoint(const std::filesystem::path& path)
    {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
            throw std::invalid_argument("工作区不允许访问符号链接或目录联接");
        }
        if (attributes == INVALID_FILE_ATTRIBUTES)
        {
            const DWORD error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            {
                throw std::runtime_error("无法检查工作区路径");
            }
        }
    }

    std::filesystem::path EnsureSessionWorkspace(const MessageTarget& target)
    {
        if (!target.IsValid())
        {
            throw std::invalid_argument("工作区仅在有效的 QQ 会话中可用");
        }
        namespace fs = std::filesystem;
        const fs::path root = fs::absolute("data/workspaces") /
            (target.GetKind() == TargetKind::Group ? "group" : "private") /
            std::to_string(target.GetNumber());

        auto current = root.root_path();
        for (const auto& part : root.relative_path())
        {
            current /= part;
            RejectWorkspaceReparsePoint(current);
        }
        fs::create_directories(root);
        return root;
    }
}
