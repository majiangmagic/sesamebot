#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>
#include <bcrypt.h>
#include <nlohmann/json.hpp>

#include "sesame/config/ConfigFiles.h"
#include "sesame/config/ConfigManager.h"
#include "sesame/plugin/PluginAbi.h"
#include "Preview.h"

namespace
{
    namespace fs = std::filesystem;
    using Json = nlohmann::json;
    using sesame::ToolContext;
    using sesame::ToolResult;
    constexpr std::size_t MAX_IMAGE_BYTES = 16 * 1024 * 1024;
    constexpr const char* CANDIDATES = "meme.candidates";

    Json ReadJson(const fs::path& path)
    {
        std::ifstream stream(path, std::ios::binary);
        return stream ? Json::parse(stream, nullptr, false) : Json();
    }

    std::string Field(const Json& item, const char* key)
    {
        const auto value = item.find(key);
        return value != item.end() && value->is_string() ? value->get<std::string>() : "";
    }

    template <typename T>
    T Get(const Json& item, const char* key, T fallback)
    {
        try { return item.value(key, fallback); }
        catch (const Json::exception&) { return fallback; }
    }

    std::string Trim(const std::string& value)
    {
        const auto start = value.find_first_not_of(" \t\r\n");
        return start == std::string::npos ? "" :
            value.substr(start, value.find_last_not_of(" \t\r\n") - start + 1);
    }

    std::string ReadFile(const fs::path& path)
    {
        std::error_code error;
        if (!fs::is_regular_file(path, error))
        {
            return {};
        }
        const auto size = fs::file_size(path, error);
        if (error || size == 0 || size > MAX_IMAGE_BYTES)
        {
            return {};
        }
        std::ifstream stream(path, std::ios::binary);
        std::string bytes(static_cast<std::size_t>(size), '\0');
        return stream.read(bytes.data(), static_cast<std::streamsize>(size)) ? bytes : "";
    }

    bool WriteFile(const fs::path& path, const std::string& bytes)
    {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        stream.close();
        return static_cast<bool>(stream);
    }

    std::string Sha256(const std::string& bytes)
    {
        BCRYPT_ALG_HANDLE algorithm = nullptr;
        if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        {
            return {};
        }
        unsigned char digest[32];
        const auto status = BCryptHash(algorithm, nullptr, 0,
            reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
            static_cast<ULONG>(bytes.size()), digest, sizeof(digest));
        BCryptCloseAlgorithmProvider(algorithm, 0);
        if (status < 0)
        {
            return {};
        }
        std::ostringstream hex;
        hex << std::setfill('0') << std::hex;
        for (unsigned char byte : digest)
        {
            hex << std::setw(2) << static_cast<unsigned int>(byte);
        }
        return hex.str();
    }

    std::string ImageExtension(const std::string& raw)
    {
        if (raw.compare(0, 3, "\xff\xd8\xff") == 0) return ".jpg";
        if (raw.compare(0, 8, "\x89PNG\r\n\x1a\n") == 0) return ".png";
        if (raw.compare(0, 4, "GIF8") == 0) return ".gif";
        if (raw.compare(0, 4, "RIFF") == 0 && raw.size() >= 12 &&
            raw.compare(8, 4, "WEBP") == 0) return ".webp";
        if (raw.compare(0, 2, "BM") == 0) return ".bmp";
        return {};
    }

    Json Tags(const Json& value)
    {
        Json tags = Json::array();
        if (value.is_array())
        {
            for (const auto& tag : value)
            {
                if (!tag.is_string()) continue;
                const auto text = Trim(tag.get<std::string>());
                if (!text.empty()) tags.push_back(text);
            }
        }
        else if (value.is_string())
        {
            auto input = value.get<std::string>();
            const std::string separator = "，";
            for (auto index = input.find(separator); index != std::string::npos;
                 index = input.find(separator, index + 1))
            {
                input.replace(index, separator.size(), ",");
            }
            std::istringstream stream(input);
            for (std::string tag; std::getline(stream, tag, ',');)
            {
                tag = Trim(tag);
                if (!tag.empty()) tags.push_back(tag);
            }
        }
        return tags;
    }

    std::string TagsText(const Json& entry, const char* separator)
    {
        std::string text;
        for (const auto& tag : entry["tags"])
        {
            if (!text.empty()) text += separator;
            text += tag.get<std::string>();
        }
        return text;
    }

    std::string VectorText(const Json& entry)
    {
        std::string text = "图片含义：" + Field(entry, "caption");
        const auto category = Field(entry, "category");
        if (!category.empty()) text += "\n分类：" + category;
        const auto tags = TagsText(entry, "、");
        if (!tags.empty()) text += "\n标签：" + tags;
        return text;
    }

    std::vector<float> Vector(const Json& entry)
    {
        const auto it = entry.find("embedding");
        if (it == entry.end() || !it->is_array()) return {};
        std::vector<float> vector;
        for (const auto& item : *it)
        {
            if (!item.is_number()) return {};
            vector.push_back(item.get<float>());
        }
        return vector;
    }

    double Cosine(const std::vector<float>& left, const std::vector<float>& right)
    {
        if (left.size() != right.size()) return 0;
        double dot = 0, leftNorm = 0, rightNorm = 0;
        for (std::size_t i = 0; i < left.size(); ++i)
        {
            const double x = left[i], y = right[i];
            dot += x * y;
            leftNorm += x * x;
            rightNorm += y * y;
        }
        return leftNorm > 0 && rightNorm > 0 ? dot / std::sqrt(leftNorm * rightNorm) : 0;
    }

    Json Error(const std::string& message)
    {
        return {{"ok", false}, {"error", message}};
    }

    ToolResult AsToolResult(const Json& payload)
    {
        return payload.value("ok", false) ? ToolResult::Success(payload.dump())
                                          : ToolResult::Failure(payload.dump());
    }

    fs::path Inside(const fs::path& root, const std::string& relative)
    {
        if (relative.empty()) return {};
        std::error_code error;
        const auto base = fs::weakly_canonical(fs::absolute(root), error);
        if (error) return {};
        const auto path = fs::weakly_canonical(base / fs::u8path(relative), error);
        if (error || !fs::is_regular_file(path, error)) return {};
        const auto local = path.lexically_relative(base);
        return !local.empty() && *local.begin() != L".." ? path : fs::path{};
    }

    int SearchLimit(const Json& args)
    {
        const auto limit = args.find("limit");
        if (limit == args.end()) return 3;
        if (limit->is_number_integer())
        {
            return static_cast<int>(std::clamp(limit->get<double>(), 1.0, 6.0));
        }
        try
        {
            const auto text = Trim(Field(args, "limit"));
            std::size_t end = 0;
            const long number = std::stol(text, &end);
            if (end == text.size()) return static_cast<int>(std::clamp(number, 1L, 6L));
        }
        catch (const std::exception&) {}
        return 3;
    }

    class MemeLibrary
    {
    public:
        explicit MemeLibrary(sesame::IBotContext& context)
            : m_context(context),
              m_config(sesame::LoadPluginConfig("meme", "astrbot_plugin_sesame_meme_config.json")),
              m_masterIds(sesame::ConfigManager().Load().masterIds)
        {
            m_spacing = std::chrono::seconds(std::max(0, Get(m_config, "cooldown_seconds", 90)));
            m_maxPerReply = std::max(1, Get(m_config, "max_per_reply", 1));
            m_minScore = Get(m_config, "min_score", 0.35);
            m_category = Get(m_config, "category", std::string("全部"));
            const auto categoryPath = fs::u8path(m_category);
            if (categoryPath.empty() || categoryPath.has_root_path() ||
                categoryPath.filename() != categoryPath || m_category.find(':') != std::string::npos ||
                categoryPath == L"." || categoryPath == L"..")
            {
                m_category = "全部";
            }

            const auto index = ReadJson(m_root / "index.json");
            if (index.is_array())
            {
                for (auto entry : index)
                {
                    const auto id = Field(entry, "id");
                    if (id.empty()) continue;
                    if (!Get(entry, "deleted", false))
                    {
                        if (Field(entry, "file").empty()) continue;
                        entry["tags"] = Tags(Get(entry, "tags", Json()));
                        if (Field(entry, "category").empty()) entry["category"] = "全部";
                        if (Field(entry, "text").empty()) entry["text"] = VectorText(entry);
                        if (Field(entry, "sha256").empty())
                        {
                            const auto raw = ReadFile(PathOf(entry));
                            if (!raw.empty()) entry["sha256"] = Sha256(raw);
                        }
                    }
                    m_entries[id] = std::move(entry);
                }
            }
            else
            {
                std::error_code error;
                m_indexValid = !fs::exists(m_root / "index.json", error) && !error;
            }
            ImportLegacyPacks();
        }

        void StartIndexing()
        {
            m_worker = std::thread([this] {
                std::unique_lock<std::mutex> lock(m_workerMutex);
                while (!m_stopping)
                {
                    lock.unlock();
                    try
                    {
                        const auto result = Reindex();
                        if (!Get(result, "ok", false) && !m_stopping && m_context.GetLogger())
                        {
                            m_context.GetLogger()->Write(sesame::LogLevel::Debug, "meme",
                                                         Field(result, "error"));
                        }
                    }
                    catch (const std::exception& error)
                    {
                        if (m_context.GetLogger())
                            m_context.GetLogger()->Write(sesame::LogLevel::Warn, "meme", error.what());
                    }
                    lock.lock();
                    m_workerWake.wait_for(lock, std::chrono::seconds(90),
                                          [this] { return m_stopping.load(); });
                }
            });
        }

        ~MemeLibrary()
        {
            {
                std::lock_guard<std::mutex> lock(m_workerMutex);
                m_stopping = true;
            }
            m_workerWake.notify_one();
            if (m_worker.joinable()) m_worker.join();
        }

        ToolResult Search(const ToolContext& context, const Json& args)
        {
            auto& allowed = context.TurnValues(CANDIDATES);
            allowed.clear();
            const auto query = Trim(Field(args, "query"));
            if (query.empty()) return AsToolResult(Error("需要一句描述"));
            if (Count() == 0) return AsToolResult(Error("库里还没有表情"));

            const auto queryVector = Embed(query);
            struct Match
            {
                double score;
                std::string id;
                std::string caption;
                std::string file;
            };
            std::vector<Match> matches;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                for (const auto& [id, entry] : m_entries)
                {
                    if (Get(entry, "deleted", false)) continue;
                    auto score = Cosine(queryVector, Vector(entry));
                    auto caption = Field(entry, "caption");
                    if (score <= 0)
                    {
                        const auto labels = caption + " " + TagsText(entry, " ");
                        score = labels.find(query) != std::string::npos ? 0.3 : 0.0;
                    }
                    if (score > 0)
                    {
                        matches.push_back({score, id, std::move(caption), Field(entry, "file")});
                    }
                }
            }
            std::stable_sort(matches.begin(), matches.end(),
                             [](const Match& a, const Match& b) { return a.score > b.score; });
            Json listing = Json::array();
            std::vector<std::pair<int, fs::path>> tiles;
            const auto limit = static_cast<std::size_t>(SearchLimit(args));
            std::size_t picked = 0;
            for (const auto& match : matches)
            {
                if (match.score < m_minScore || picked >= limit) break;
                ++picked;
                const auto path = Inside(m_root, match.file);
                if (path.empty()) continue;
                const auto number = static_cast<int>(listing.size() + 1);
                listing.push_back({{"n", number}, {"id", match.id}, {"caption", match.caption},
                                   {"score", std::round(match.score * 1000) / 1000}});
                tiles.emplace_back(number, path);
                allowed.push_back(match.id);
            }
            if (listing.empty())
            {
                auto error = Error(picked ? "候选图都读不出来" : "没有够贴切的表情");
                error["best"] = matches.empty() ? 0.0 :
                    std::round(matches.front().score * 1000) / 1000;
                return AsToolResult(error);
            }
            auto result = AsToolResult({{"ok", true}, {"candidates", listing},
                {"hint", "按编号查看拼图。挑中后调用 send_meme，传入该图的 id。"}});
            const auto preview = meme::ContactSheet(tiles);
            if (!preview.empty())
            {
                result.AddImageUrl("data:image/jpeg;base64," + meme::Base64(preview));
            }
            return result;
        }

        ToolResult Send(const ToolContext& context, const Json& args)
        {
            auto id = Trim(Field(args, "id"));
            const auto& candidates = context.TurnValues(CANDIDATES);
            const auto pick = args.find("pick");
            if (id.empty() && pick != args.end() && pick->is_number_integer())
            {
                const double number = pick->get<double>();
                if (number >= 1 && number <= static_cast<double>(candidates.size()))
                {
                    id = candidates[static_cast<std::size_t>(number) - 1];
                }
            }
            if (id.empty()) return AsToolResult(Error("需要候选 id"));
            if (!context.GetTarget().IsValid() || context.IsSilent())
                return AsToolResult(Error("本轮无法排队发送"));
            if (!candidates.empty() &&
                std::find(candidates.begin(), candidates.end(), id) == candidates.end())
                return AsToolResult(Error("这个 id 不在刚才的候选里，先 search_meme"));

            const auto path = LookupPath(id);
            if (path.empty()) return AsToolResult(Error("找不到对应表情，先 search_meme"));
            auto& pending = context.DeferredReplies("meme");
            if (pending.size() >= static_cast<std::size_t>(m_maxPerReply))
            {
                return AsToolResult(Error("本轮表情已达上限"));
            }

            const auto file = "file:///" + path.generic_u8string();
            pending.push_back(Json({{"type", "image"}, {"data", {{"file", file}}}}).dump());
            return AsToolResult({{"ok", true}, {"id", id}, {"queued", true}});
        }

        ToolResult Collect(const ToolContext& context, const Json& args)
        {
            const auto caption = Trim(Field(args, "caption"));
            if (caption.empty()) return AsToolResult(Error("需要一句描述"));
            const auto url = Trim(Field(args, "url"));
            auto raw = url.empty() ? ReadCurrentImage(context) : ReadSource(url);
            if (raw.empty())
            {
                return AsToolResult(Error(url.empty() ? "当前消息里没有可存的图" : "取不到图片"));
            }
            if (raw.size() > MAX_IMAGE_BYTES) return AsToolResult(Error("图太大，不收"));
            const auto extension = ImageExtension(raw);
            if (extension.empty()) return AsToolResult(Error("文件不是支持的图片格式"));

            const auto digest = Sha256(raw);
            if (digest.empty()) return AsToolResult(Error("计算图片摘要失败"));
            const auto name = digest.substr(0, 12) + extension;
            const auto id = Sha256(m_category + '\0' + name).substr(0, 12);
            if (id.empty()) return AsToolResult(Error("生成图片 ID 失败"));
            const auto relative = "images/" + m_category + "/" + name;
            const auto now = std::time(nullptr);
            std::tm local{};
            localtime_s(&local, &now);
            std::ostringstream addedAt;
            addedAt << std::put_time(&local, "%Y-%m-%d %H:%M:%S");
            Json entry = {{"id", id}, {"file", relative}, {"category", m_category},
                          {"caption", caption}, {"tags", Tags(Get(args, "tags", Json()))},
                          {"sha256", digest}, {"added_at", addedAt.str()}};
            entry["text"] = VectorText(entry);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                for (const auto& [existingId, existing] : m_entries)
                {
                    if (Field(existing, "sha256") == digest)
                    {
                        auto duplicate = Error("库里已经有这张了");
                        duplicate["id"] = existingId;
                        return AsToolResult(duplicate);
                    }
                }
                if (!StoreImage(id, entry, raw))
                {
                    return AsToolResult(Error("保存图片或索引失败"));
                }
            }
            TryEmbed(id, Field(entry, "text"));
            return AsToolResult({{"ok", true}, {"id", id}, {"caption", caption}, {"count", Count()}});
        }

        std::size_t Count()
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return std::count_if(m_entries.begin(), m_entries.end(),
                [](const auto& item) { return !Get(item.second, "deleted", false); });
        }

        std::string Hint(const ToolContext& context)
        {
            if (!context.GetTarget().IsValid() || !Get(m_config, "enable", true)) return {};
            std::lock_guard<std::mutex> lock(m_hintMutex);
            auto& nudged = context.TurnValues("meme.nudged");
            if (!nudged.empty() || Count() == 0) return {};
            const auto now = std::chrono::steady_clock::now();
            for (auto it = m_lastHint.begin(); it != m_lastHint.end();)
            {
                if (now - it->second >= m_spacing) it = m_lastHint.erase(it);
                else ++it;
            }
            const auto session = context.GetTarget().ToSessionId();
            if (m_lastHint.count(session) != 0 ||
                m_random(m_engine) >= Get(m_config, "probability", 0.6)) return {};
            nudged.emplace_back("1");
            if (m_spacing.count() > 0) m_lastHint[session] = now;

            std::string master;
            if (!m_masterIds.empty())
            {
                std::istringstream ids(m_masterIds);
                for (std::string id; std::getline(ids, id, ',');)
                {
                    id = Trim(id);
                    if (!id.empty() && (master.empty() || id < master)) master = id;
                }
            }
            return "<meme_note>\n发表情是这个群的常态，别舍不得用。\n"
                "这轮回复之前，先调 search_meme 找几张看看，有贴切的就用 send_meme 发一张。\n"
                "只有明显不搭（比如在讲正事、报错、严肃话题）才不发。\n"
                "发的时候别在正文里解释你在发表情。\n"
                "遇到喜欢的图想存的时候，先问一下主人" +
                (master.empty() ? "" : "（" + master + "）") +
                "行不行，等对方答应了再调 save_meme。\n</meme_note>";
        }

        Json Reindex()
        {
            std::lock_guard<std::mutex> rebuildLock(m_rebuildMutex);
            std::vector<std::pair<std::string, std::string>> pending;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                for (const auto& [id, entry] : m_entries)
                {
                    if (!Get(entry, "deleted", false) && Vector(entry).empty())
                        pending.emplace_back(id, Field(entry, "text"));
                }
            }
            std::size_t done = 0;
            for (const auto& [id, content] : pending)
            {
                if (m_stopping) break;
                if (!TryEmbed(id, content))
                {
                    auto error = Error("补向量失败，请检查 Ollama 的 bge-m3 服务及索引写入权限");
                    error["embedded"] = done;
                    return error;
                }
                ++done;
            }
            return {{"ok", true}, {"embedded", done}, {"total", Count()}};
        }

        void RegisterWebRoutes()
        {
            for (const std::string name : {"list", "thumb", "file", "update", "delete", "reindex"})
            {
                m_context.RegisterWebRoute(name, [this, name](const sesame::HttpRequest& request) {
                    return Manage(name, request);
                });
            }
        }

    private:
        fs::path PathOf(const Json& entry) const
        {
            return Inside(m_root, Field(entry, "file"));
        }

        fs::path LookupPath(const std::string& id)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto it = m_entries.find(id);
            return it == m_entries.end() ? fs::path{} : PathOf(it->second);
        }

        std::string ReadSource(const std::string& source)
        {
            if (source.rfind("https://", 0) == 0 || source.rfind("http://", 0) == 0)
            {
                if (auto* http = m_context.GetHttpClient())
                {
                    auto response = http->GetBinary(source, "");
                    if (response.succeeded) return std::move(response.body);
                }
                return {};
            }
            auto local = source.rfind("file:///", 0) == 0 ? source.substr(8) : source;
            if (local.empty() || local.find('\0') != std::string::npos) return {};
            const auto path = fs::u8path(local);
            if (path.root_name().native().size() > 2) return {};
            return ReadFile(path);
        }

        std::string ReadCurrentImage(const ToolContext& context)
        {
            if (!context.GetInputImages().empty())
            {
                auto raw = ReadSource(context.GetInputImages().front());
                if (!raw.empty()) return raw;
            }
            if (context.GetReplyToMessageId() == 0) return {};
            const auto response = m_context.CallAction("get_msg",
                Json({{"message_id", context.GetReplyToMessageId()}}).dump());
            const auto message = Json::parse(response, nullptr, false);
            const auto segments = message.find("message");
            if (segments == message.end() || !segments->is_array()) return {};
            for (const auto& segment : *segments)
            {
                const auto data = segment.find("data");
                if (Field(segment, "type") != "image" || data == segment.end()) continue;
                const auto url = Field(*data, "url");
                auto raw = ReadSource(url);
                return raw.empty() ? ReadSource(Field(*data, "file")) : raw;
            }
            return {};
        }

        std::vector<float> Embed(const std::string& content)
        {
            auto* http = m_context.GetHttpClient();
            if (!http || content.empty()) return {};
            const auto endpoint = Get(m_config, "embedding_url",
                                      std::string("http://127.0.0.1:11434/api/embeddings"));
            const auto model = Get(m_config, "embedding_model", std::string("bge-m3"));
            const auto response = http->PostJson(endpoint,
                Json({{"model", model}, {"prompt", content}}).dump(), "");
            return response.succeeded ? Vector(Json::parse(response.body, nullptr, false))
                                      : std::vector<float>{};
        }

        bool TryEmbed(const std::string& id, const std::string& text)
        {
            const auto embedding = Embed(text);
            if (embedding.empty()) return false;
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto it = m_entries.find(id);
            if (it == m_entries.end() || Field(it->second, "text") != text) return true;
            auto entry = it->second;
            entry["embedding"] = embedding;
            return CommitEntry(id, entry);
        }

        bool SaveIndex()
        {
            if (!m_indexValid) return false;
            std::error_code error;
            fs::create_directories(m_root, error);
            if (error) return false;

            Json data = Json::array();
            for (const auto& item : m_entries) data.push_back(item.second);
            const auto temp = m_root / "index.json.tmp";
            const auto index = m_root / "index.json";
            if (WriteFile(temp, data.dump(2)) &&
                MoveFileExW(temp.c_str(), index.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                return true;
            }
            fs::remove(temp, error);
            return false;
        }

        // 调用方持有索引锁。写盘失败时恢复内存中的旧记录。
        bool CommitEntry(const std::string& id, const Json& entry)
        {
            auto& slot = m_entries[id];
            auto previous = std::move(slot);
            slot = entry;
            if (SaveIndex()) return true;
            if (previous.is_null()) m_entries.erase(id);
            else slot = std::move(previous);
            return false;
        }

        bool StoreImage(const std::string& id, const Json& entry, const std::string& raw)
        {
            const auto current = m_entries.find(id);
            if (current != m_entries.end() && !Get(current->second, "deleted", false))
                return false;
            std::error_code error;
            const auto target = m_root / fs::u8path(Field(entry, "file"));
            fs::create_directories(target.parent_path(), error);
            if (error) return false;
            const bool exists = fs::exists(target, error);
            if (error || (exists && ReadFile(target) != raw)) return false;
            if (!exists && !WriteFile(target, raw))
            {
                fs::remove(target, error);
                return false;
            }
            if (CommitEntry(id, entry)) return true;
            if (!exists) fs::remove(target, error);
            return false;
        }

        void ImportLegacyPacks()
        {
            if (!m_indexValid) return;
            fs::path packs;
            const auto configured = Get(m_config, "legacy_packs", sesame::ConfigManager::ReadEnvironment(
                "SESAME_MEME_LEGACY_PACKS", ""));
            if (!configured.empty())
            {
                packs = fs::u8path(configured);
            }
            else
            {
                const wchar_t* astrbot = _wgetenv(L"ASTRBOT_ROOT");
                const wchar_t* profile = _wgetenv(L"USERPROFILE");
                if (!astrbot && !profile) return;
                const fs::path root = astrbot ? fs::path(astrbot) : fs::path(profile) / ".astrbot";
                packs = root / "data" / "plugin_data" / "meme_manager" / "packs";
            }
            std::error_code error;
            for (const auto& pack : fs::directory_iterator(packs, error))
            {
                const auto meta = ReadJson(pack.path() / "semantic_metadata.json");
                const auto images = meta.find("images");
                if (images == meta.end() || !images->is_object()) continue;
                for (const auto& item : *images)
                {
                    const auto caption = Trim(Field(item, "caption"));
                    if (caption.empty()) continue;
                    const auto source = Inside(pack.path() / "memes",
                        fs::u8path(Field(item, "relative_path")).lexically_relative("memes")
                            .generic_u8string());
                    if (source.empty()) continue;
                    const auto category = source.parent_path().filename().u8string();
                    const auto name = source.filename().u8string();
                    const auto id = Sha256(category + '\0' + name).substr(0, 12);
                    if (id.empty() || m_entries.count(id)) continue;
                    const auto raw = ReadFile(source);
                    if (ImageExtension(raw).empty()) continue;
                    const auto relative = "images/" + category + "/" + name;
                    Json entry = {{"id", id}, {"file", relative}, {"category", category},
                                  {"caption", caption}, {"tags", Tags(Get(item, "tags", Json()))},
                                  {"sha256", Sha256(raw)}};
                    entry["text"] = VectorText(entry);
                    StoreImage(id, entry, raw);
                }
            }
        }

        Json List()
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto listing = Json::array();
            std::size_t indexed = 0;
            std::size_t dimension = 0;
            for (const auto& [id, entry] : m_entries)
            {
                if (Get(entry, "deleted", false)) continue;
                const auto path = PathOf(entry);
                const auto extension = path.extension().wstring();
                std::error_code error;
                const auto bytes = fs::file_size(path, error);
                const auto vector = Vector(entry);
                if (!vector.empty())
                {
                    dimension = vector.size();
                    ++indexed;
                }
                auto item = entry;
                item.erase("embedding");
                item.erase("sha256");
                item.erase("text");
                item["size"] = error ? 0 : bytes;
                item["animated"] = extension == L".gif" || extension == L".webp";
                item["has_vector"] = !vector.empty();
                listing.push_back(std::move(item));
            }
            std::sort(listing.begin(), listing.end(), [](const Json& a, const Json& b) {
                return std::make_pair(Field(a, "category"), Field(a, "id")) <
                       std::make_pair(Field(b, "category"), Field(b, "id"));
            });
            const auto count = listing.size();
            return {{"ok", true}, {"entries", std::move(listing)}, {"total", count},
                    {"with_vector", indexed}, {"dim", dimension},
                    {"data_dir", fs::absolute(m_root).u8string()}};
        }

        Json Update(const std::string& id, const Json& args)
        {
            const auto caption = Trim(Field(args, "caption"));
            if (caption.empty()) return Error("需要一句描述");
            std::string text;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                const auto it = m_entries.find(id);
                if (it == m_entries.end() || Get(it->second, "deleted", false))
                    return Error("没有这个 id");
                auto entry = it->second;
                entry["caption"] = caption;
                entry["tags"] = Tags(Get(args, "tags", Json()));
                entry.erase("embedding");
                text = VectorText(entry);
                entry["text"] = text;
                if (!CommitEntry(id, entry)) return Error("写入表情索引失败");
            }
            return {{"ok", true}, {"id", id}, {"embedded", TryEmbed(id, text)}};
        }

        Json Delete(const std::string& id)
        {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                const auto it = m_entries.find(id);
                if (it == m_entries.end() || Get(it->second, "deleted", false))
                    return Error("没有这个 id");
                const auto path = PathOf(it->second);
                if (!CommitEntry(id, {{"id", id}, {"deleted", true}}))
                    return Error("写入表情索引失败");
                if (!path.empty())
                {
                    const auto used = std::any_of(m_entries.begin(), m_entries.end(),
                        [&](const auto& entry) { return PathOf(entry.second) == path; });
                    if (!used)
                    {
                        std::error_code error;
                        fs::remove(path, error);
                        if (error && m_context.GetLogger())
                        {
                            m_context.GetLogger()->Write(sesame::LogLevel::Warn, "meme",
                                "无法移除已删除表情的文件 " + path.u8string());
                        }
                    }
                }
            }
            return {{"ok", true}, {"id", id}, {"total", Count()}};
        }

        static sesame::HttpReply WebJson(const Json& data, int status = 200)
        {
            sesame::HttpReply reply;
            reply.statusCode = status;
            reply.body = data.dump();
            return reply;
        }

        sesame::HttpReply Manage(const std::string& name, const sesame::HttpRequest& request)
        {
            const bool media = name == "thumb" || name == "file";
            if (request.method != ((media || name == "list") ? "GET" : "POST"))
                return WebJson(Error("请求方法错误"), 405);
            if (name == "list") return WebJson(List());
            if (name == "reindex")
            {
                const auto result = Reindex();
                return WebJson(result, result.value("ok", false) ? 200 : 500);
            }
            if (media)
            {
                // 稳定 ID 由十六进制字符组成。
                const std::string query = "&" + request.query;
                const auto start = query.find("&id=");
                if (start == std::string::npos) return WebJson(Error("缺少 id"), 400);
                const auto id = query.substr(start + 4, query.find('&', start + 4) - (start + 4));
                const auto path = LookupPath(id);
                if (path.empty()) return WebJson(Error("图片文件不见了"), 404);
                auto bytes = name == "thumb" ? meme::Thumbnail(path) : ReadFile(path);
                if (bytes.empty()) return WebJson(Error("图片无法预览"), 404);
                const auto ext = ImageExtension(bytes);
                if (ext.empty()) return WebJson(Error("图片格式不支持"), 400);
                sesame::HttpReply reply;
                reply.contentType = "image/" + (ext == ".jpg" ? "jpeg" : ext.substr(1));
                reply.body = std::move(bytes);
                return reply;
            }
            const auto type = request.headers.find("content-type");
            if (type == request.headers.end() || type->second.find("application/json") != 0)
                return WebJson(Error("请求需要 JSON"), 400);
            auto args = Json::parse(request.body, nullptr, false);
            if (!args.is_object() || Field(args, "id").empty())
                return WebJson(Error("缺少 id"), 400);
            const auto result = name == "update" ? Update(Field(args, "id"), args) :
                                                  Delete(Field(args, "id"));
            return WebJson(result, result.value("ok", false) ? 200 : 400);
        }

        sesame::IBotContext& m_context;
        const fs::path m_root = "memes";
        Json m_config;
        std::string m_masterIds;
        bool m_indexValid = true;
        std::chrono::seconds m_spacing{90};
        int m_maxPerReply = 1;
        double m_minScore = 0.35;
        std::string m_category;
        std::mutex m_mutex;
        std::mutex m_rebuildMutex;
        std::mutex m_workerMutex;
        std::condition_variable m_workerWake;
        std::atomic<bool> m_stopping{false};
        std::thread m_worker;
        std::map<std::string, Json> m_entries;
        std::mutex m_hintMutex;
        std::map<std::string, std::chrono::steady_clock::time_point> m_lastHint;
        std::mt19937 m_engine{std::random_device{}()};
        std::uniform_real_distribution<double> m_random;
    };

    class MemeTool final : public sesame::ITool
    {
    public:
        using Handler = ToolResult (MemeLibrary::*)(const ToolContext&, const Json&);

        MemeTool(std::string name, std::string description, std::string schema, Handler handler)
            : m_name(std::move(name)), m_description(std::move(description)),
              m_schema(std::move(schema)), m_handler(handler)
        {
        }

        void Bind(MemeLibrary& library) { m_library = &library; }
        const std::string& GetName() const override { return m_name; }
        const std::string& GetDescription() const override { return m_description; }
        const std::string& GetParametersJson() const override { return m_schema; }

        ToolResult Execute(const ToolContext& context, const std::string& arguments) override
        {
            const auto args = Json::parse(arguments.empty() ? "{}" : arguments, nullptr, false);
            if (!args.is_object()) return AsToolResult(Error("工具参数需要 JSON 对象"));
            return (m_library->*m_handler)(context, args);
        }

    private:
        std::string m_name;
        std::string m_description;
        std::string m_schema;
        Handler m_handler;
        MemeLibrary* m_library = nullptr;
    };

    const sesame::PluginManifest MANIFEST = [] {
        sesame::PluginManifest value;
        value.name = "meme";
        value.version = "0.4.0";
        value.author = "sesamebot";
        value.description = "表情包搜索、发送与收藏";
        return value;
    }();

    class MemePlugin final : public sesame::IPlugin
    {
    public:
        const sesame::PluginManifest& GetManifest() const override { return MANIFEST; }

        void OnLoad(sesame::IBotContext& context) override
        {
            m_library = std::make_unique<MemeLibrary>(context);
            for (auto* tool : {&m_search, &m_send, &m_save})
            {
                tool->Bind(*m_library);
                context.RegisterTool(tool);
            }
            context.RegisterUserHint("meme.nudge", [this](const ToolContext& turn) {
                return m_library->Hint(turn);
            });
            m_library->RegisterWebRoutes();
            m_library->StartIndexing();
            if (auto* logger = context.GetLogger())
            {
                logger->Write(sesame::LogLevel::Info, "plugin",
                    "meme loaded, entries=" + std::to_string(m_library->Count()));
            }
        }

        void OnUnload() override {}

    private:
        std::unique_ptr<MemeLibrary> m_library;
        MemeTool m_search{
            "search_meme", "按意思找表情，返回带编号的候选拼图以及每张图的 id。看完后用 send_meme 发送贴切的候选。",
            R"({"type":"object","properties":{"query":{"type":"string","description":"想表达的意思"},"limit":{"type":"integer","description":"候选数量，默认 3，最多 6"}},"required":["query"]})",
            &MemeLibrary::Search};
        MemeTool m_send{
            "send_meme", "用 search_meme 返回的 id，将表情排在本轮正文之后发送。只发图时，调用后让正文为空。",
            R"({"type":"object","properties":{"id":{"type":"string","description":"候选 id"}},"required":["id"]})",
            &MemeLibrary::Send};
        MemeTool m_save{
            "save_meme", "经主人同意后收藏一张表情。先从当前消息、引用或最近聊天里找到要收藏的那张图。"
            "如果本轮还没看过它，先调用 view_image。确认画面后用同一张图的 URL 收藏。"
            "描述写画面、动作、表情、配字和适合什么时候发，标签也从这些内容提取。"
            "谁发的、谁要求收藏、当前在聊什么都不作为描述或标签。找不到图或看不清时先询问。",
            R"({"type":"object","properties":{"caption":{"type":"string","description":"画面内容和适用场景，用于搜索"},"url":{"type":"string","description":"同一张图的地址或本地路径，留空取当前消息里的第一张图"},"tags":{"type":"string","description":"画面和适用场景的关键词，用逗号分隔"}},"required":["caption"]})",
            &MemeLibrary::Collect};
    };
}

SESAME_PLUGIN_EXPORT int SesamePluginApiVersion()
{
    return sesame::PLUGIN_API_VERSION;
}

SESAME_PLUGIN_EXPORT const sesame::PluginManifest* SesamePluginManifest()
{
    return &MANIFEST;
}

SESAME_PLUGIN_EXPORT sesame::IPlugin* SesamePluginCreate(sesame::IBotContext*)
{
    return new MemePlugin();
}

SESAME_PLUGIN_EXPORT void SesamePluginDestroy(sesame::IPlugin* plugin)
{
    delete plugin;
}
