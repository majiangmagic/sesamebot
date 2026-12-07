cmake_minimum_required(VERSION 3.20)

# 项目名与未来发布名保持一致；C 语言用于编译 SQLite amalgamation
project(SesameBot VERSION 0.1.0 LANGUAGES C CXX)

# 全项目统一 C++17，禁止编译器扩展以保证可移植
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 统一输出目录，便于定位产物
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# 为独立运行目录准备配置文件，保留用户已编辑的副本。
foreach(config_file IN ITEMS
    framework.json
    plugins/memory.json
    plugins/meme.json
    plugins/voice_reply.json
    plugins/watch_video.json
    plugins/bili_feed.json
)
    set(runtime_config "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/config/${config_file}")
    if(NOT EXISTS "${runtime_config}")
        configure_file("config/${config_file}" "${runtime_config}" COPYONLY)
    endif()
endforeach()

# MSVC 编译选项：按语言区分，C 文件只做最小编码设置
if(MSVC)
    add_compile_options(
        $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
        $<$<COMPILE_LANGUAGE:CXX>:/W4>
        $<$<COMPILE_LANGUAGE:CXX>:/permissive->
        $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>
        $<$<COMPILE_LANGUAGE:C>:/utf-8>)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

# 关键构建正确性设置：MSVC 的 /showIncludes 输出是本地化的。
# 在中文 Windows 上它是「注意: 包含文件:」，Ninja 只认一个固定前缀，
# 若与实际输出不一致则头文件依赖完全丢失，修改头文件不会重编包含它的源文件，
# 会造成类大小不一致导致的栈越界崩溃（本项目已因此崩溃过一次）。
# 判据是系统 UI 语言，而不是控制台代码页。
# 关键构建正确性说明：MSVC 的 /showIncludes 输出是本地化的，Ninja 依赖前缀
# 必须与实际输出一致，否则头文件依赖会丢失，修改头文件不会重编包含它的源文件，
# 会造成类大小不一致导致的栈越界崩溃（本项目已因此崩溃过一次）。
# CMake 3.31 在 Ninja 生成器下能自动探测该前缀；下面仅在其探测失败时兜底。
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
    if(NOT CMAKE_CL_SHOWINCLUDES_PREFIX)
        execute_process(
            COMMAND powershell -NoProfile -Command "(Get-UICulture).Name"
            OUTPUT_VARIABLE SESAME_UI_CULTURE
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        if(SESAME_UI_CULTURE MATCHES "^zh")
            set(CMAKE_CL_SHOWINCLUDES_PREFIX "注意: 包含文件:" CACHE STRING
                "Localized MSVC /showIncludes prefix (Chinese UI)" FORCE)
            message(STATUS "SesameBot: /showIncludes prefix set to Chinese (${SESAME_UI_CULTURE})")
        else()
            set(CMAKE_CL_SHOWINCLUDES_PREFIX "Note: including file:" CACHE STRING
                "Localized MSVC /showIncludes prefix (English UI)" FORCE)
            message(STATUS "SesameBot: /showIncludes prefix set to English (${SESAME_UI_CULTURE})")
        endif()
    endif()
endif()

# 公开头文件目录与第三方依赖目录
set(SESAME_PUBLIC_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/include")
set(SESAME_THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/third_party")

include(Faiss.cmake)

option(SESAME_BUILD_CONSOLE_WINDOW "Build the native Windows console window" OFF)
if(WIN32 AND SESAME_BUILD_CONSOLE_WINDOW)
    add_subdirectory(ui/windows)
endif()

# SQLite 静态库：官方 amalgamation，编译进主程序，无外部 DLL 依赖
add_library(sesame-sqlite STATIC
    "${SESAME_THIRD_PARTY}/sqlite/sqlite-amalgamation-3540100/sqlite3.c")

target_include_directories(sesame-sqlite PUBLIC
    "${SESAME_THIRD_PARTY}/sqlite/sqlite-amalgamation-3540100")

target_compile_definitions(sesame-sqlite PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_DQS=0
    SQLITE_DEFAULT_MEMSTATUS=0
    SQLITE_OMIT_DEPRECATED)

# 第三方代码不参与本项目警告等级，避免噪音淹没自有代码的告警
if(MSVC)
    target_compile_options(sesame-sqlite PRIVATE /W0)
endif()

# 框架和插件共用的配置静态库
add_library(sesame-config STATIC
    src/config/ConfigFiles.cpp
    src/config/ConfigManager.cpp
    src/mcp/McpServerConfig.cpp
)

target_include_directories(sesame-config
    PUBLIC "${SESAME_PUBLIC_INCLUDE}"
    PRIVATE "${SESAME_THIRD_PARTY}"
)

# 核心运行时静态库：领域模型、接口契约、日志、传输层、模型层、工具层、插件层
add_library(sesame-core STATIC
    src/api/BotTypes.cpp
    src/api/InboundEvent.cpp
    src/api/MessageTypes.cpp
    src/api/OneBotTypes.cpp
    src/config/PersonaProvider.cpp
    src/core/AgentLoop.cpp
    src/core/BotMessageTracker.cpp
    src/core/BotRuntime.cpp
    src/core/InboundMessageHandler.cpp
    src/core/LlmSemanticGate.cpp
    src/core/MessageSender.cpp
    src/core/MessageContext.cpp
    src/core/ProactiveScheduler.cpp
    src/core/RoleMarker.cpp
    src/core/SessionHistory.cpp
    src/core/TaskScheduler.cpp
    src/core/WakeupPolicy.cpp
    src/domain/Session.cpp
    src/llm/DeepSeekClient.cpp
    src/llm/LlmTypes.cpp
    src/llm/ModelProviders.cpp
    src/logging/FileLogger.cpp
    src/media/ImageProcessor.cpp
    src/logging/Logger.cpp
    src/mcp/McpSession.cpp
    src/mcp/McpToolProvider.cpp
    src/net/HttpClient.cpp
    src/plugin/PluginHost.cpp
    src/storage/PluginDatabase.cpp
    src/storage/SqliteStore.cpp
    src/storage/SessionWorkspace.cpp
    src/tools/BasicTools.cpp
    src/tools/WorkspaceTool.cpp
    src/tools/ToolRegistry.cpp
    src/tools/WebSearchTools.cpp
    src/transport/onebot/OneBotClientTransport.cpp
    src/transport/onebot/OneBotMessageLookup.cpp
    src/transport/onebot/OneBotMessageSender.cpp
    src/transport/onebot/OneBotProtocol.cpp
    src/transport/onebot/OneBotTransport.cpp
    src/transport/platform/Sha1Base64.cpp
    src/transport/platform/WebSocketClient.cpp
    src/transport/platform/WebSocketFrame.cpp
    src/transport/platform/WebSocketServer.cpp
    src/webui/HttpServer.cpp
    src/webui/WebUiApi.cpp
)

target_include_directories(sesame-core
    PUBLIC "${SESAME_PUBLIC_INCLUDE}"
    PRIVATE "${SESAME_THIRD_PARTY}"
)

target_link_libraries(sesame-core PUBLIC sesame-config)

# 平台依赖：Winsock 用于 OneBot 传输，WinHTTP 用于模型调用，SQLite 用于持久化
if(WIN32)
    target_link_libraries(sesame-core PUBLIC ws2_32 winhttp gdiplus sesame-sqlite PRIVATE sesame-faiss crypt32)
endif()

# 可执行入口，只负责依赖装配
add_executable(sesamebot main.cpp)

# 主程序需要 nlohmann/json 解析协议端返回的消息数据
target_include_directories(sesamebot PRIVATE "${SESAME_THIRD_PARTY}")

target_link_libraries(sesamebot PRIVATE sesame-core shlwapi)

# 离线单元测试：不依赖网络与进程，覆盖唤醒策略全部分支
add_executable(sesame-tests tests/unit/wakeup_policy_test.cpp)

target_link_libraries(sesame-tests PRIVATE sesame-core)

# 离线单元测试：历史注入序列的协议规范化（窗口切在 assistant 上等场景）
add_executable(sesame-history-tests tests/unit/session_history_test.cpp)

target_link_libraries(sesame-history-tests PRIVATE sesame-core)

# 离线单元测试：SESAME_MCP_SERVERS 的解析（不联网、不起进程）
add_executable(sesame-mcp-tests tests/unit/mcp_config_test.cpp)

target_link_libraries(sesame-mcp-tests PRIVATE sesame-core)

add_executable(sesame-inbound-queue-tests tests/unit/inbound_event_queue_test.cpp)

target_include_directories(sesame-inbound-queue-tests PRIVATE "${CMAKE_SOURCE_DIR}/src/transport/onebot")

target_link_libraries(sesame-inbound-queue-tests PRIVATE sesame-core)

# 打开测试时注册 ctest
enable_testing()

add_test(NAME wakeup_policy COMMAND sesame-tests)

add_test(NAME session_history COMMAND sesame-history-tests)

add_test(NAME mcp_config COMMAND sesame-mcp-tests)

add_test(NAME inbound_event_queue COMMAND sesame-inbound-queue-tests)

# 群转发插件：转发已有消息、跨群广播
add_library(sesame-plugin-group-forward SHARED plugins/group_forward/main.cpp)

target_compile_definitions(sesame-plugin-group-forward PRIVATE SESAME_PLUGIN_EXPORTS)

target_include_directories(sesame-plugin-group-forward PRIVATE
    "${SESAME_PUBLIC_INCLUDE}" "${SESAME_THIRD_PARTY}")

set_target_properties(sesame-plugin-group-forward PROPERTIES
    OUTPUT_NAME "sesame_plugin_group_forward"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
)

# 表情包插件：从本地图库挑一张图发出去
add_library(sesame-plugin-meme SHARED plugins/meme/main.cpp plugins/meme/Preview.cpp)

target_compile_definitions(sesame-plugin-meme PRIVATE SESAME_PLUGIN_EXPORTS)

target_include_directories(sesame-plugin-meme PRIVATE
    "${SESAME_PUBLIC_INCLUDE}" "${SESAME_THIRD_PARTY}")

target_link_libraries(sesame-plugin-meme PRIVATE sesame-config bcrypt crypt32 gdiplus ole32 windowscodecs)

set_target_properties(sesame-plugin-meme PROPERTIES
    OUTPUT_NAME "sesame_plugin_meme"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
)

# B 站插件：通过 MCP 获取首页推荐并生成封面联系图
add_library(sesame-plugin-bili-feed SHARED plugins/bili_feed/main.cpp)

target_compile_definitions(sesame-plugin-bili-feed PRIVATE SESAME_PLUGIN_EXPORTS)

target_include_directories(sesame-plugin-bili-feed PRIVATE
    "${SESAME_PUBLIC_INCLUDE}" "${SESAME_THIRD_PARTY}")

target_link_libraries(sesame-plugin-bili-feed PRIVATE sesame-config gdiplus shlwapi)

set_target_properties(sesame-plugin-bili-feed PROPERTIES
    OUTPUT_NAME "sesame_plugin_bili_feed"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
)

# 语音回复插件：MiniMax 合成 wav，走 record 段发送
add_library(sesame-plugin-voice-reply SHARED plugins/voice_reply/main.cpp)

target_compile_definitions(sesame-plugin-voice-reply PRIVATE SESAME_PLUGIN_EXPORTS)

target_include_directories(sesame-plugin-voice-reply PRIVATE
    "${SESAME_PUBLIC_INCLUDE}" "${SESAME_THIRD_PARTY}")

target_link_libraries(sesame-plugin-voice-reply PRIVATE sesame-config)

set_target_properties(sesame-plugin-voice-reply PROPERTIES
    OUTPUT_NAME "sesame_plugin_voice_reply"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
)

# 长期记忆插件：向量存储与语义检索
add_library(sesame-plugin-memory SHARED plugins/memory/main.cpp)

target_compile_definitions(sesame-plugin-memory PRIVATE SESAME_PLUGIN_EXPORTS)

target_include_directories(sesame-plugin-memory PRIVATE
    "${SESAME_PUBLIC_INCLUDE}" "${SESAME_THIRD_PARTY}")

target_link_libraries(sesame-plugin-memory PRIVATE sesame-core)

set_target_properties(sesame-plugin-memory PROPERTIES
    OUTPUT_NAME "sesame_plugin_memory"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
)

# 看视频插件：场景帧、字幕与指定时刻截图
add_library(sesame-plugin-watch-video SHARED plugins/watch_video/main.cpp)

target_compile_definitions(sesame-plugin-watch-video PRIVATE SESAME_PLUGIN_EXPORTS)

target_include_directories(sesame-plugin-watch-video PRIVATE
    "${SESAME_PUBLIC_INCLUDE}" "${SESAME_THIRD_PARTY}")

target_link_libraries(sesame-plugin-watch-video PRIVATE sesame-config gdiplus crypt32)

set_target_properties(sesame-plugin-watch-video PROPERTIES
    OUTPUT_NAME "sesame_plugin_watch_video"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
)

# 沉默权插件：模型判断这轮不该接话
add_library(sesame-plugin-window-chat SHARED plugins/window_chat/main.cpp)

target_compile_definitions(sesame-plugin-window-chat PRIVATE SESAME_PLUGIN_EXPORTS)

target_include_directories(sesame-plugin-window-chat PRIVATE
    "${SESAME_PUBLIC_INCLUDE}" "${SESAME_THIRD_PARTY}")

set_target_properties(sesame-plugin-window-chat PROPERTIES
    OUTPUT_NAME "sesame_plugin_window_chat"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
)

# 空间插件：发/看/删说说与权限
add_library(sesame-plugin-qzone SHARED plugins/qzone/main.cpp)

target_compile_definitions(sesame-plugin-qzone PRIVATE SESAME_PLUGIN_EXPORTS)

target_include_directories(sesame-plugin-qzone PRIVATE
    "${SESAME_PUBLIC_INCLUDE}" "${SESAME_THIRD_PARTY}")

set_target_properties(sesame-plugin-qzone PROPERTIES
    OUTPUT_NAME "sesame_plugin_qzone"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
)

# view_image plugin: download an image URL, tile animated frames into 3x3 sheets,
# flatten alpha onto white, scale oversized static images, hand the result to the model.
add_library(sesame-plugin-view-image SHARED plugins/view_image/main.cpp)

target_compile_definitions(sesame-plugin-view-image PRIVATE SESAME_PLUGIN_EXPORTS)

target_include_directories(sesame-plugin-view-image PRIVATE
    ${SESAME_PUBLIC_INCLUDE} ${SESAME_THIRD_PARTY})

target_link_libraries(sesame-plugin-view-image PRIVATE gdiplus shlwapi)

set_target_properties(sesame-plugin-view-image PROPERTIES
    OUTPUT_NAME "sesame_plugin_view_image"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/plugins
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/plugins
)
