#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include <nlohmann/json.hpp>
#include <windows.h>

#include "sesame/core/MessageSender.h"
#include "sesame/config/ConfigFiles.h"
#include "sesame/config/ConfigManager.h"
#include "sesame/plugin/PluginAbi.h"

namespace
{
    using Json = nlohmann::json;
    namespace fs = std::filesystem;

    const sesame::PluginManifest MANIFEST{
        "voice_reply", "0.2.0", "sesamebot", "按需把本轮最终答复合成为 QQ 语音"
    };

    std::string Text(const Json& object, const char* key)
    {
        const auto value = object.find(key);
        return value != object.end() && value->is_string() ? value->get<std::string>() : "";
    }

    std::string Trim(const std::string& text)
    {
        const auto start = text.find_first_not_of(" \r\n\t");
        return start == std::string::npos ? "" :
            text.substr(start, text.find_last_not_of(" \r\n\t") - start + 1);
    }

    std::string Environment(const char* name)
    {
        return Trim(sesame::ConfigManager::ReadEnvironment(name, ""));
    }

    Json ReadJson(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return file ? Json::parse(file, nullptr, false) : Json();
    }

    Json ReadAstrBotProvider(const Json& local)
    {
        const auto configured = local.find("astrbot_config_path");
        const auto source = configured != local.end() && configured->is_string()
            ? configured->get<std::string>() : Environment("SESAME_VOICE_ASTRBOT_CONFIG");
        if (source.empty()) return {};
        const auto config = ReadJson(fs::u8path(source));
        const auto providers = config.find("provider");
        if (providers != config.end() && providers->is_array())
        {
            for (const auto& provider : *providers)
            {
                if (Text(provider, "id") == "minimax_tts") return provider;
            }
        }
        return {};
    }

    struct Settings
    {
        std::string key;
        std::string endpoint;
        std::string model;

        static Settings Load()
        {
            const auto local = sesame::LoadPluginConfig("voice_reply");
            const auto legacy = ReadAstrBotProvider(local);
            const auto read = [&](const char* env, const char* field, const char* fallback,
                                  bool environmentFirst = false) {
                auto value = environmentFirst ? Environment(env) : Trim(Text(local, field));
                if (value.empty()) value = environmentFirst ? Trim(Text(local, field)) : Environment(env);
                if (value.empty()) value = Trim(Text(legacy, field));
                return value.empty() ? std::string(fallback) : value;
            };
            return {read("MINIMAX_API_KEY", "api_key", "", true),
                    read("MINIMAX_TTS_API_BASE", "api_base", "https://api.minimax.cn/v1/t2a_v2"),
                    read("MINIMAX_TTS_MODEL", "model", "speech-2.8-hd")};
        }

        bool IsConfigured() const { return !key.empty() && key.find_first_of("\r\n") == std::string::npos; }
    };

    struct Profile
    {
        const char* name;
        const char* voice;
        const char* language;
        const char* languageBoost;
    };

    Profile SelectProfile(std::string character)
    {
        character = Trim(character);
        std::transform(character.begin(), character.end(), character.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (character == "fubuki" || character == "吹雪" || character == "白上吹雪" ||
            character == "白上" || character == "shirakami")
            return {"白上吹雪", "fbk10501", "日文", "Japanese"};
        return {"派蒙", "paimon1026", "中文", "Chinese"};
    }

    std::string SpeechText(const std::string& text)
    {
        std::size_t characters = 0;
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if ((static_cast<unsigned char>(text[i]) & 0xc0) != 0x80 && characters++ == 1000)
                return text.substr(0, i);
        }
        return text;
    }

    int HexDigit(char digit)
    {
        if (digit >= '0' && digit <= '9') return digit - '0';
        if (digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
        if (digit >= 'A' && digit <= 'F') return digit - 'A' + 10;
        return -1;
    }

    std::string DecodeWave(const std::string& hex)
    {
        if (hex.size() % 2 != 0) return {};
        std::string wave;
        wave.reserve(hex.size() / 2);
        for (std::size_t i = 0; i < hex.size(); i += 2)
        {
            const int high = HexDigit(hex[i]);
            const int low = HexDigit(hex[i + 1]);
            if (high < 0 || low < 0) return {};
            wave.push_back(static_cast<char>(high * 16 + low));
        }
        return wave.size() > 12 && wave.compare(0, 4, "RIFF") == 0 &&
            wave.compare(8, 4, "WAVE") == 0 ? wave : std::string();
    }

    class TemporaryWave
    {
    public:
        ~TemporaryWave()
        {
            if (!m_path.empty())
            {
                std::error_code error;
                fs::remove(m_path, error);
            }
        }

        bool Write(const std::string& wave)
        {
            const auto directory = fs::temp_directory_path();
            wchar_t name[MAX_PATH]{};
            if (!GetTempFileNameW(directory.c_str(), L"ssv", 0, name)) return false;
            m_path = name;
            auto wavPath = m_path;
            wavPath.replace_extension(L".wav");
            if (!MoveFileExW(m_path.c_str(), wavPath.c_str(), 0)) return false;
            m_path.swap(wavPath);
            std::ofstream file(m_path, std::ios::binary | std::ios::trunc);
            file.write(wave.data(), static_cast<std::streamsize>(wave.size()));
            file.close();
            return static_cast<bool>(file);
        }

        std::string Uri() const { return "file:///" + m_path.generic_u8string(); }

    private:
        fs::path m_path;
    };

    class VoiceReplyTool final : public sesame::ITool
    {
    public:
        const std::string& GetName() const override { return m_name; }
        const std::string& GetDescription() const override { return m_description; }
        const std::string& GetParametersJson() const override { return m_schema; }

        void Bind(sesame::IBotContext& context)
        {
            m_context = &context;
            m_settings = Settings::Load();
            if (!m_settings.IsConfigured())
                Warn("未配置 MiniMax TTS 密钥，语音请求将保留文字回复");
        }

        sesame::ToolResult Execute(const sesame::ToolContext& turn, const std::string& raw) override
        {
            if (!turn.GetTarget().IsValid())
                return sesame::ToolResult::Failure("本轮没有可发送语音的会话。");
            if (!m_settings.IsConfigured())
                return sesame::ToolResult::Failure("语音合成未配置，请直接回复文字。");
            const auto args = Json::parse(raw.empty() ? "{}" : raw, nullptr, false);
            if (!args.is_object())
                return sesame::ToolResult::Failure("voice_reply 的参数需要是 JSON 对象。");

            const auto profile = SelectProfile(Text(args, "character"));
            turn.SetReplyHandler([this, profile](sesame::IMessageSender& sender,
                const sesame::MessageTarget& target, const std::string& answer, std::int64_t quote) {
                return SendVoice(sender, target, answer, quote, profile);
            });

            return sesame::ToolResult::Success(
                std::string("本轮使用") + profile.name + "音色，只能使用" + profile.language +
                "。请直接写适合朗读的自然口语短句，不要用 Markdown、链接、列表、"
                "括号动作或表情标签，也不要解释已转语音。");
        }

    private:
        void Warn(const std::string& message) const
        {
            if (auto* logger = m_context->GetLogger())
                logger->Write(sesame::LogLevel::Warn, "voice_reply", message);
        }

        std::string Synthesize(const std::string& answer, const Profile& profile) const
        {
            auto* http = m_context->GetHttpClient();
            if (!http) return {};
            const Json request{
                {"model", m_settings.model}, {"text", SpeechText(answer)}, {"stream", false},
                {"language_boost", profile.languageBoost},
                {"voice_setting", {{"voice_id", profile.voice}, {"speed", 1.0}, {"vol", 1.0}, {"pitch", 0}}},
                {"audio_setting", {{"sample_rate", 32000}, {"bitrate", 128000}, {"format", "wav"}}}
            };
            const auto response = http->PostJson(m_settings.endpoint, request.dump(),
                "Authorization: Bearer " + m_settings.key + "\r\n");
            if (!response.succeeded)
            {
                Warn("MiniMax 请求失败，HTTP 状态 " + std::to_string(response.statusCode));
                return {};
            }
            const auto payload = Json::parse(response.body, nullptr, false);
            const auto status = payload.find("base_resp");
            const auto data = payload.find("data");
            if (status == payload.end() || !status->is_object() ||
                !status->contains("status_code") || status->at("status_code") != 0)
            {
                Warn("MiniMax 返回合成错误");
                return {};
            }
            return data == payload.end() ? std::string() : DecodeWave(Text(*data, "audio"));
        }

        std::optional<bool> SendVoice(sesame::IMessageSender& sender, const sesame::MessageTarget& target,
                                      const std::string& answer, std::int64_t quote,
                                      const Profile& profile) const
        {
            const auto text = Trim(answer);
            if (text.empty()) return std::nullopt;
            TemporaryWave file;
            std::string segments;
            try
            {
                const auto wave = Synthesize(text, profile);
                if (wave.empty() || !file.Write(wave))
                {
                    Warn("合成未生成可发送的 WAV，本轮保留文字");
                    return std::nullopt;
                }
                auto message = Json::array();
                if (quote != 0)
                    message.push_back({{"type", "reply"}, {"data", {{"id", std::to_string(quote)}}}});
                message.push_back({{"type", "record"}, {"data", {{"file", file.Uri()}}}});
                segments = message.dump();
            }
            catch (const std::exception&)
            {
                Warn("语音准备失败，本轮保留文字");
                return std::nullopt;
            }
            return sender.SendSegments(target, segments);
        }

        sesame::IBotContext* m_context = nullptr;
        Settings m_settings;
        const std::string m_name = "voice_reply";
        const std::string m_description =
            "把本轮最终答复转成语音。仅在用户明确要求发语音、用语音说或朗读时调用。"
            "默认用派蒙音色说中文。用户明确要求日语或白上吹雪时用 fubuki，说日文。"
            "调用后直接写要朗读的最终答复。";
        const std::string m_schema =
            R"({"type":"object","properties":{"character":{"type":"string","description":"paimon：派蒙中文，默认。fubuki：白上吹雪日文。","default":"paimon"}}})";
    };

    class VoiceReplyPlugin final : public sesame::IPlugin
    {
    public:
        const sesame::PluginManifest& GetManifest() const override { return MANIFEST; }

        void OnLoad(sesame::IBotContext& context) override
        {
            m_tool.Bind(context);
            context.RegisterTool(&m_tool);
        }

        void OnUnload() override {}

    private:
        VoiceReplyTool m_tool;
    };
}

SESAME_PLUGIN_EXPORT int SesamePluginApiVersion() { return sesame::PLUGIN_API_VERSION; }
SESAME_PLUGIN_EXPORT const sesame::PluginManifest* SesamePluginManifest() { return &MANIFEST; }
SESAME_PLUGIN_EXPORT sesame::IPlugin* SesamePluginCreate(sesame::IBotContext*) { return new VoiceReplyPlugin; }
SESAME_PLUGIN_EXPORT void SesamePluginDestroy(sesame::IPlugin* plugin) { delete plugin; }
