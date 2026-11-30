#pragma once

#include <filesystem>

#include "sesame/api/BotTypes.h"

namespace sesame
{
    // 返回并创建会话的绝对工作区目录。
    std::filesystem::path EnsureSessionWorkspace(const MessageTarget& target);

    void RejectWorkspaceReparsePoint(const std::filesystem::path& path);
}
