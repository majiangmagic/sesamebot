# SesameBot

一个用 C++17 编写的轻量 QQ 机器人上层，通过 **OneBot v11** 协议对接协议端（如 snowluma）。

目标不是重写协议，而是替换掉笨重的上层框架：保留「能力以工具形式交付、判断权交给模型」的设计思想，用可维护、可测试、可插件化的实现重做运行时。

## 特性

- **OneBot v11 反向 WebSocket**：自实现握手与帧编解码，无第三方网络库
- **模型工具调用循环**：模型自己决定调用哪个工具，支持多步与超时控制
- **插件系统**：C ABI 边界，动态库加载，插件只依赖头文件
- **唤醒策略**：@、唤醒词、回复机器人、续聊窗口，避免无谓的 token 消耗
- **人设与会话**：角色卡目录、会话历史注入、上下文裁剪
- **WebUI 控制台**使用 Vue 和 TypeScript，提供进程启停、实时日志、会话、插件、表情库、记忆和角色卡管理。
- **零硬编码**：端口、模型、密钥、路径、唤醒词全部来自环境变量

## 已实现的插件

全部能力都以**工具**形式注册给模型，不设固定触发词；另通过「每轮提示」告知模型这些能力存在。

| 插件 | 工具 | 依赖 |
|---|---|---|
| `group_forward` | `forward_message_to_group(s)`、`broadcast_content_to_group(s)` | Snowluma 群消息接口 |
| `meme` | `search_meme` / `send_meme` / `save_meme` | Ollama `bge-m3` 向量 |
| `memory` | `memory_recall` / `memory_person` / `memory_relations` / `memory_video` / `remember_video` / `memory_recent_videos` | Ollama `bge-m3` |
| `bili_feed` | `bili_feed()` | 已登录的 Polylens B 站 MCP `bili_get_feed`、B 站详情接口、GDI+ |
| `view_image` | `view_image` | GDI+（动图拼格、缩放） |
| `watch_video` | `watch_video(path, force)` / `video_snapshot(path, at, count)` | `ffmpeg`、`ffprobe`、GDI+。下载 HTTP(S) 直链使用 Windows 的 `curl.exe` |
| `qzone` | `qzone_post` / `qzone_list` / `qzone_detail` / `qzone_delete` / `qzone_set_privacy` / `qzone_rewrite` | 协议端空间接口 |
| `voice_reply` | `voice_reply(text)` | Windows 语音合成 |
| `window_chat` | `stay_silent(reason)` | 无 |

内置工具：`send_text`、`get_current_time`、`mention`、`reply`、`web_search`、`read_url`。

会话工作区保存在启动目录的 `data/workspaces/group/<群号>` 或 `data/workspaces/private/<QQ号>`。模型通过 `workspace_list`、`workspace_read` 和 `workspace_write` 使用相对路径列目录、读取和保存 UTF-8 文本。视频 MCP 下载会由宿主按当前会话指定工作区作为直接输出目录，群广播使用下载工具返回的绝对路径。

`bili_feed()` 通过 MCP 刷新一次 B 站首页推荐，按推荐顺序去重并取前 18 条，补简介和封面后过滤最近 30 天看过的视频。全部看过时保留原列表。返回编号清单和每张 3×3 的封面图。MCP 未注册、登录失效或没有可用推荐时返回失败。详情和封面请求使用 Netscape Cookie 文件，路径可通过 `SESAME_BILI_COOKIES_PATH` 设置，也可沿用 `config/legacy/astrbot_plugin_sesame_bili_feed_config.json` 的 `cookies_path`。

`watch_video` 接受本地文件或 HTTP(S) 视频直链，按场景变化抽帧，画面变化少时等间隔抽样。优先返回内嵌软字幕，无软字幕时附画面底部的字幕带拼图。图片估算超过预算时返回 `need_approval`，主人或管理员可直接观看。两项默认配置为 `max_frames=45` 和 `token_budget=8000`，会沿用 `config/legacy/astrbot_plugin_sesame_watch_video_config.json` 中的值。FFmpeg 工具可通过 PATH、`SESAME_FFMPEG_PATH` 和 `SESAME_FFPROBE_PATH` 配置。

`video_snapshot` 一次最多取四张，返回图片和本地文件路径。截图保存在 `data/watch_video`。用户要求发到当前 QQ 群时，传 `send_to_group=true`，工具会通过群广播发送截图，并返回 `sent_to_group`。

单群和多群广播都支持纯文字 `text` 或最多 20 个有序的 `content` 消息段。图片和视频支持 `path` 或 HTTP(S) `url`，卡片用 `{"type":"card","data":{...}}`，已有合并聊天记录用 `{"type":"forward","id":"资源 ID"}`。新建合并聊天记录时，使用一个独立的 `forward` 段并传入 OneBot `nodes` 数组。

### 对接 MCP 服务器（宿主能力，非插件）

MCP 客户端按配置启动服务器子进程，经 stdio 完成 JSON-RPC 握手和 `tools/list`，再把工具注册到统一工具表。调用时转发 `tools/call`，并把返回的文本和 base64 图片整理为工具结果。

插件也能调这些工具：`IBotContext::CallTool(name, args, content, failure)`（插件 ABI v2）按名字查同一张工具表并把结果取回来，`bili_feed` 就是靠它拿 `bili_get_feed` 的推荐流、`memory_recent_videos` 的已看列表。嵌套调用使用空的 `ToolContext`，只适合取数据类工具。

MCP 配置为一个 JSON 数组。按本机安装位置填写命令和目录。要启用视频直下会话工作区，所用的 yt-dlp MCP 必须在 `ytdlp_download_video` 工具中声明字符串参数 `outputDir` 并据此设置下载目录。MCP 服务需自行安装。

```powershell
$env:SESAME_MCP_SERVERS = @'
[
  {
    "name": "bili",
    "command": "\"C:\\local-mcp\\polylens-bilibili-mcp\\.venv\\Scripts\\python.exe\" -m polylens_bilibili --transport stdio",
    "cwd": "C:\\local-mcp\\polylens-bilibili-mcp",
    "prefix": "bili_",
    "skip": ["get_version", "logout", "start_qr_login", "complete_qr_login"]
  },
  {
    "name": "ytdlp",
    "command": "\"C:\\Program Files\\nodejs\\node.exe\" \"C:\\local-mcp\\yt-dlp\\node_modules\\@kevinwatt\\yt-dlp-mcp\\lib\\index.mjs\"",
    "cwd": "C:\\local-mcp\\yt-dlp",
    "prefix": "yt_",
    "timeoutSeconds": 300,
    "hostArguments": {
      "ytdlp_download_video": {
        "outputDir": "sessionWorkspace"
      }
    }
  }
]
'@
```

字段：`name`（日志与默认前缀）、`command`（命令行，原样交给 `CreateProcessW`）、`cwd`、`prefix`（不给就用 `name_`）、`skip`（不注册的远端工具名）、`timeoutSeconds`（默认 120）、`enabled`（`false` 保留配置但不启动）。

`hostArguments` 按远端工具名声明由宿主填写的参数。`sessionWorkspace` 会传入当前会话工作区的绝对路径。框架从模型的参数列表中隐藏该参数，注册时检查远端是否声明了对应的字符串参数。MCP 子进程重启后，框架会在首次调用相关工具前重新检查。

行为：启动时串行握手（本机两个服务器合计约 2 秒）；某个服务器起不来只记 `Warn` 并继续跑其余工具；工具名会清洗成小写并加前缀，若与已有工具重名则跳过并告警；子进程在宿主退出时终止，意外死亡后下一次调用会自动重启并重新握手。这套配置实测接入 22 个工具（`polylens-bilibili` 12 个 + `yt-dlp` 10 个）。

`bili_feed` 依赖已登录的 Polylens MCP，服务器前缀配置为 `bili_`，这样远端 `get_feed` 才会以 `bili_get_feed` 注册到宿主工具表。




## 依赖

- Windows + MSVC（VS 2022 BuildTools 即可）
- CMake 3.20+ 与 Ninja
- Node.js 22.12+ 和 npm，用于编译和运行本机控制台
- 唯一第三方库：`third_party/nlohmann/json.hpp`（单头文件）
- 图片处理用系统 GDI+（`gdiplus.dll`，Windows 自带，无需安装）
- 可选：Ollama（`bge-m3`，语义检索）、`ffmpeg`、`yt-dlp`（视频抽帧）

无 vcpkg，无 OpenSSL，无 Boost。

## 构建

```powershell
.\scripts\build.ps1            # 增量构建
.\scripts\build.ps1 -Clean     # 全量重建
```

产物：

```
build\bin\sesamebot.exe              主程序
build\bin\sesame-tests.exe           离线单元测试
build\bin\plugins\*.dll              插件
build\bin\ui                        控制台静态文件
```

> 构建脚本会设置必要的前置条件。**不要直接用裸 cmake 命令构建**，也不要复用别人的 build 目录：MSVC 的 `/showIncludes` 输出本地化后，若依赖前缀与实际不一致，头文件依赖会丢失，导致修改头文件不重编包含它的源文件，进而出现类大小不一致的栈越界崩溃。

## 运行

在仓库根目录运行 `$env:SESAME_CONSOLE_ENV_FILE = Join-Path $PWD '.env'`，再运行 `node .\ui\console.mjs --open` 打开 SesameBot 控制台。控制台默认监听 `127.0.0.1:5100`，可从运行总览启动、停止和重启机器人。控制台在重启期间继续显示启动和连接进度，并从日志文件读取日志。C++ 接口端口默认为 `5098`。前端代码放在 `ui/`，可在该目录执行 `npm run dev` 预览页面。

Windows 版控制台使用 WebView2 打开无标题栏窗口。拖动顶部窄边可移动窗口，双击可切换最大化，从边缘可调整大小。若 WebView2 窗口无法初始化，启动器会用浏览器打开控制台。

在「模型提供商」中可以添加 OpenAI 兼容服务，同一服务可填写多个模型 ID。选择默认对话模型、默认视觉模型和插件覆盖后，保存即可应用到后续请求。已有 `.env` 对话和视觉配置可以继续选用。插件的文本调用默认选对话模型，图片默认选视觉模型。配置保存在运行目录的 `data/model-providers.json`，新增提供商的密钥由当前 Windows 用户加密。切换模型时，向量化、语音和 DeepSeek 专用联网工具继续使用各自的配置。

```powershell
# 必需：模型密钥只从环境变量读取，不落盘
$env:DEEPSEEK_API_KEY = 'sk-...'

# 常用配置（全部可选，括号内为默认值）
$env:SESAME_LISTEN_HOST = '127.0.0.1'      # 监听地址
$env:SESAME_LISTEN_PORT = '6199'           # 监听端口，协议端反连此端口
$env:SESAME_LLM_MODEL = 'deepseek-flash'   # 模型名
$env:SESAME_WAKE_WORDS = '大肥鱼,肥鱼,ds'  # 唤醒词，逗号分隔
$env:SESAME_PLUGIN_DIRECTORY = 'plugins'   # 插件目录
$env:SESAME_PERSONA_PATH = 'config/persona.txt'
$env:SESAME_LOG_LEVEL = 'Info'             # Trace/Debug/Info/Warn/Error

.\build\bin\sesamebot.exe
```

首次运行前把人设文件准备好：

```powershell
Copy-Item config\persona.example.txt config\persona.txt
# 然后编辑 config\persona.txt
```

### 对接 snowluma

在协议端的 `onebot_<uin>.json` 里增加一个 WebSocket 客户端：

```json
{
  "name": "sesamebot",
  "url": "ws://127.0.0.1:6199/ws",
  "role": "Universal",
  "accessToken": "",
  "messageFormat": "array",
  "reportSelfMessage": true,
  "reconnectIntervalMs": 5000,
  "enabled": true
}
```

同一协议端可以同时保留其他上层（例如 AstrBot 用 6199、SesameBot 用 6198），两者互不影响，便于灰度切换。

## 测试

```powershell
# 离线单元测试：唤醒策略全部分支，不联网
.\build\bin\sesame-tests.exe

# 集成测试（模拟协议端，不需要 QQ）
.\tests\integration\onebot_handshake_test.ps1   # 握手与事件解析
.\tests\integration\wakeup_test.ps1             # 唤醒判定
.\tests\integration\full_chain_test.ps1         # 消息 → 模型 → 工具 → 回复（需要 key）
```

## 目录结构

```
include/sesame/        对外头文件
  api/                 领域类型与协议类型
  contract/            接口契约（传输、模型）
  core/                运行时、Agent、唤醒、发送
  config/              配置与人设
  plugin/              插件接口与 ABI
  tools/               工具接口
src/                   实现
plugins/               内置与示例插件
tests/                 单元测试与集成测试
config/                人设与配置示例
docs/                  文档
```

## 设计约定

- **完全面向对象**，业务逻辑不写成自由函数，`main` 只做装配
- **标识符禁止以下划线开头或结尾**
- **每个方法、每个成员变量块前必须有一行 `//` 注释**
- 模块依赖单向：`api`/`domain`/`config`/`logging` ← `core` ← `main`
- 平台相关代码集中在 `src/transport`（Winsock）与 `src/llm`（WinHTTP），便于后续替换

## 已知限制

- 唤醒策略暂未包含语义门（第二模型判定「是否在对 bot 说话」），窗口内直接唤醒
- 会话历史仅保存在内存，重启即丢失，持久化存储尚未接入
- 未实现人设热更新、插件热加载
- QQ 消息存储、长期记忆、MCP 工具尚未移植
