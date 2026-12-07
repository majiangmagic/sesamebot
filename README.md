# SesameBot

一个用 C++17 编写的 QQ 机器人框架，通过 **OneBot v11** 对接协议端（如 SnowLuma）。入站事件会转换为统一的 `InboundEvent`，再交给平台无关的消息处理流程。

目标不是重写协议，而是替换掉笨重的上层框架：保留「能力以工具形式交付、判断权交给模型」的设计思想，用可维护、可测试、可插件化的实现重做运行时。

## 特性

- **OneBot v11 接入**：支持服务端监听和客户端连接两种模式
- **按会话并行**：`message_worker_count` 是每个群或私聊各自的并行通道上限（1–32，默认 4）；不同会话不共享通道额度，待处理消息会排队继续处理
- **模型工具调用循环**：模型自己决定调用哪个工具，支持多步与超时控制
- **插件系统**：C ABI 边界，动态库加载，插件只依赖头文件
- **唤醒策略**：@、唤醒词、回复机器人、续聊窗口，避免无谓的 token 消耗
- **人设与会话**：角色卡目录、会话历史注入、上下文裁剪
- **WebUI 控制台**使用 Vue 和 TypeScript，提供进程启停、实时日志、会话、插件、表情库、记忆和角色卡管理。
- **JSON 配置**：框架和插件参数集中在 `config/`，敏感密钥通过环境变量提供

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

`bili_feed()` 通过 MCP 刷新一次 B 站首页推荐，按推荐顺序去重并取前 18 条，补简介和封面后过滤最近 30 天看过的视频。全部看过时保留原列表。返回编号清单和每张 3×3 的封面图。MCP 未注册、登录失效或没有可用推荐时返回失败。详情和封面请求使用 Netscape Cookie 文件，在 `config/plugins/bili_feed.json` 的 `cookies_path` 填写文件路径。

`watch_video` 接受本地文件或 HTTP(S) 视频直链，按场景变化抽帧，画面变化少时等间隔抽样。优先返回内嵌软字幕，无软字幕时附画面底部的字幕带拼图。图片估算超过预算时返回 `need_approval`，主人或管理员可直接观看。在 `config/plugins/watch_video.json` 中配置抽帧上限 `max_frames`（默认 45）、图片预算 `token_budget`（默认 8000）和 FFmpeg 工具路径。

`video_snapshot` 一次最多取四张，返回图片和本地文件路径。截图保存在 `data/watch_video`。用户要求发到当前 QQ 群时，传 `send_to_group=true`，工具会通过群广播发送截图，并返回 `sent_to_group`。

单群和多群广播都支持纯文字 `text` 或最多 20 个有序的 `content` 消息段。图片和视频支持 `path` 或 HTTP(S) `url`，卡片用 `{"type":"card","data":{...}}`，已有合并聊天记录用 `{"type":"forward","id":"资源 ID"}`。新建合并聊天记录时，使用一个独立的 `forward` 段并传入 OneBot `nodes` 数组。

### 对接 MCP 服务器（宿主能力，非插件）

MCP 客户端按配置启动服务器子进程，经 stdio 完成 JSON-RPC 握手和 `tools/list`，再把工具注册到统一工具表。调用时转发 `tools/call`，并把返回的文本和 base64 图片整理为工具结果。

插件也能调这些工具：`IBotContext::CallTool(name, args, content, failure)`（插件 ABI v2）按名字查同一张工具表并把结果取回来，`bili_feed` 就是靠它拿 `bili_get_feed` 的推荐流、`memory_recent_videos` 的已看列表。嵌套调用使用空的 `ToolContext`，只适合取数据类工具。

在 `config/framework.json` 的 `mcp_servers` 中填写服务器数组。

```json
{
  "mcp_servers": [
  {
    "name": "bili",
    "command": "\"<bilibili-mcp-directory>\\.venv\\Scripts\\python.exe\" -m polylens_bilibili --transport stdio",
    "cwd": "<bilibili-mcp-directory>",
    "prefix": "bili_",
    "skip": ["get_version", "logout", "start_qr_login", "complete_qr_login"]
  },
  {
    "name": "ytdlp",
    "command": "\"<node-executable>\" \"<yt-dlp-mcp-directory>\\node_modules\\@kevinwatt\\yt-dlp-mcp\\lib\\index.mjs\"",
    "cwd": "<yt-dlp-mcp-directory>",
    "prefix": "yt_",
    "timeoutSeconds": 300,
    "hostArguments": {
      "ytdlp_download_video": {
        "outputDir": "sessionWorkspace"
      }
    }
  }
  ]
}
```

字段：`name`（日志与默认前缀）、`command`（命令行，原样交给 `CreateProcessW`）、`cwd`、`prefix`（不给就用 `name_`）、`skip`（不注册的远端工具名）、`timeoutSeconds`（默认 120）、`enabled`（`false` 保留配置但不启动）。

`hostArguments` 按远端工具名声明由宿主填写的参数。`sessionWorkspace` 会传入当前会话工作区的绝对路径。框架从模型的参数列表中隐藏该参数，注册时检查远端是否声明了对应的字符串参数。MCP 子进程重启后，框架会在首次调用相关工具前重新检查。

行为：启动时串行握手（本机两个服务器合计约 2 秒）；某个服务器起不来只记 `Warn` 并继续跑其余工具；工具名会清洗成小写并加前缀，若与已有工具重名则跳过并告警；子进程在宿主退出时终止，意外死亡后下一次调用会自动重启并重新握手。这套配置实测接入 22 个工具（`polylens-bilibili` 12 个 + `yt-dlp` 10 个）。

`bili_feed` 依赖已登录的 Polylens MCP，服务器前缀配置为 `bili_`，这样远端 `get_feed` 才会以 `bili_get_feed` 注册到宿主工具表。




## 依赖

- Windows + MSVC（VS 2022 BuildTools 即可）
- CMake 3.20+、Ninja 和 VS 2022 C++ Build Tools
- Node.js 22.12+ 和 npm，用于编译和运行本机控制台
- `third_party/nlohmann/json.hpp` 和 SQLite amalgamation
- CMake 配置时下载的 FAISS CPU 依赖
- 图片处理用系统 GDI+（`gdiplus.dll`，Windows 自带，无需安装）
- 可选：Ollama（`bge-m3`，语义检索）、`ffmpeg`、`yt-dlp`（视频抽帧）

项目不依赖 vcpkg、OpenSSL 或 Boost。

## 构建

在源码目录运行构建脚本。输出目录是必填参数，可使用相对路径或绝对路径。

```powershell
.\scripts\build.ps1 -BuildDirectory .\build
.\scripts\build.ps1 -BuildDirectory .\build -Clean
```

相对路径以当前 PowerShell 工作目录为基准。`-Clean` 会先清理并重建 C++ 目标。主程序、插件、控制台和前端位于所选目录的 `bin` 子目录。构建不会自动覆盖独立发行目录中的配置、数据或程序。

在 `config/framework.json` 中设置 `message_worker_count` 控制每个群或私聊各自的并行通道上限，范围为 1 到 32，默认 4。每个会话独立使用自己的通道额度，消息模型与工具调用可同时运行。超过上限的消息会排队，空出通道后继续处理。

以上命令会生成以下产物。

```
build/bin/sesamebot.exe              机器人运行时
build/bin/sesame-console.exe         Windows 桌面窗口
build/bin/plugins/*.dll              插件
build/bin/ui                         控制台静态文件
build/bin/sesame-*-tests.exe         离线测试程序
```

> 构建脚本会设置必要的前置条件。**不要直接用裸 cmake 命令构建**，也不要复用别人的 build 目录：MSVC 的 `/showIncludes` 输出本地化后，若依赖前缀与实际不一致，头文件依赖会丢失，导致修改头文件不重编包含它的源文件，进而出现类大小不一致的栈越界崩溃。

## 运行

构建完成后，在源码目录启动控制台服务和机器人：

```powershell
node .\ui\console.mjs --start --open
```

控制台默认监听 `127.0.0.1:5100`，可在运行总览启动、停止和重启机器人。控制台默认使用当前源码目录的 `config/`，运行时和插件来自 `build/bin/`。前端代码位于 `ui/`，可在该目录执行 `npm run dev` 预览页面。

Windows 版控制台使用 WebView2 打开无标题栏窗口。拖动顶部窄边可移动窗口，双击可切换最大化，从边缘可调整大小。若 WebView2 窗口无法初始化，启动器会用浏览器打开控制台。

在「模型提供商」中可以添加 OpenAI 兼容服务，同一服务可填写多个模型 ID。选择默认对话模型、默认视觉模型和插件覆盖后，保存即可应用到后续请求。插件的文本调用默认选对话模型，图片默认选视觉模型。控制台将设置保存到 `config/model-providers.json`，提供商密钥由当前 Windows 用户加密。已有的 `data/model-providers.json` 在首次保存前仍可读取。向量化、语音和 DeepSeek 专用联网工具使用各自的配置。

### 配置

框架和插件配置统一放在项目内的 `config/`，文件使用 UTF-8 JSON。

- `framework.json` 管理唤醒词、续聊、权限、OneBot 接入、模型默认值、日志、MCP 和控制台设置。修改唤醒词时直接编辑 `wake_words` 数组。QQ 号和群号用字符串填写。
- `plugins/` 下按插件名存放已支持的参数，包括长期记忆 `memory`、表情包 `meme`、语音回复 `voice_reply`、视频 `watch_video` 和 B 站推荐 `bili_feed`。
- 已填写的 JSON 字段优先。省略字段或填 `null` 会沿用原有的环境变量、插件旧配置或内置默认值。`false`、`0` 和空数组可用于接受这些值的字段。例如将 `wake_words` 设为 `[]` 可以清空唤醒词。
- DeepSeek 和 MiniMax 密钥可继续通过 `DEEPSEEK_API_KEY` 和 `MINIMAX_API_KEY` 提供。B 站 Cookie 内容保存在原文件中，JSON 只填写路径。

修改后重启机器人生效。修改 `console_port` 需要重启控制台。受控启动会启用 C++ 的本地 HTTP 接口供控制台查询。现有插件的相对资源路径仍以运行工作目录为基准。

常规 `build/bin/sesamebot.exe` 优先读取项目的配置。独立运行目录使用可执行文件旁的 `config/`，构建时会补齐缺失的初始 JSON。需要指定其他目录时，启动前设置 `SESAME_CONFIG_DIRECTORY`，可使用绝对路径。模型提供商配置由控制台保存，不会被构建脚本覆盖。

### 对接 SnowLuma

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
# 离线单元测试
.\build\bin\sesame-tests.exe
.\build\bin\sesame-history-tests.exe
.\build\bin\sesame-mcp-tests.exe

# 集成测试（模拟协议端，不需要 QQ）
.\tests\integration\onebot_handshake_test.ps1   # 握手与事件解析
.\tests\integration\wakeup_test.ps1             # 唤醒判定
.\tests\integration\full_chain_test.ps1         # 消息 → 模型 → 工具 → 回复（需要 key）
```

## 目录结构

```
include/sesame/        对外头文件
  api/                 统一事件、领域类型与协议类型
  contract/            消息来源、模型等接口契约
  core/                运行时、Agent、消息处理与唤醒
  config/              配置与人设
  plugin/              插件接口与 ABI
  tools/               工具接口
src/                   实现
  transport/onebot/    OneBot 事件解析与动作适配
  transport/platform/  WebSocket 和平台通用传输组件
plugins/               内置与示例插件
tests/                 单元测试与集成测试
config/                人设与配置示例
docs/                  文档
```

## 当前边界

- 每个群或私聊独立限制并行通道；`message_worker_count` 默认 4，不同会话之间不共享额度。
- 当前消息来源适配器为 OneBot v11。新增来源需要实现 `IMessageSource` 并转换成 `InboundEvent`。
- WebSocket 接入支持 `ws://`，未实现 TLS WebSocket (`wss://`)。
- 配置变更通常在机器人重启后生效。模型提供商设置由控制台管理，密钥保存在当前 Windows 用户保护的数据中。
