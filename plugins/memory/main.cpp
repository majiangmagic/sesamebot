#include "DatabaseStore.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <tuple>

#include "sesame/plugin/PluginAbi.h"

namespace
{
    using namespace memory;
    using sesame::ToolContext;
    using sesame::ToolResult;
    using Clock = std::chrono::steady_clock;

    std::string Lower(std::string text)
    {
        for (char& c : text)
        {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        return text;
    }

    std::set<std::string> Split(std::string text)
    {
        for (const std::string separator : {"，", "、", "；"})
        {
            for (auto pos = text.find(separator); pos != std::string::npos;
                 pos = text.find(separator, pos + 1))
                text.replace(pos, separator.size(), ",");
        }
        std::replace(text.begin(), text.end(), ';', ',');
        std::istringstream input(text);
        std::set<std::string> set;
        for (std::string value; std::getline(input, value, ',');)
        {
            value = Trim(value);
            if (!value.empty()) set.insert(value);
        }
        return set;
    }

    std::string Cut(const std::string& text, std::size_t count, const std::string& suffix = "")
    {
        std::size_t end = 0;
        for (; end < text.size(); ++end)
        {
            if ((static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) continue;
            if (count == 0) return text.substr(0, end) + suffix;
            --count;
        }
        return text;
    }

    std::string Stamp(double time, const char* format = "%m-%d %H:%M")
    {
        const auto secs = static_cast<std::time_t>(time);
        std::tm local{};
        localtime_s(&local, &secs);
        std::ostringstream output;
        output << std::put_time(&local, format);
        return output.str();
    }

    bool IsQq(const std::string& value)
    {
        return !value.empty() && value.find_first_not_of("0123456789") == std::string::npos;
    }

    std::string RenderForMemory(const sesame::InboundEvent& event)
    {
        const auto raw = Json::parse(event.GetRawJson(), nullptr, false);
        const auto segments = Value(raw, "message", Json());
        if (!segments.is_array()) return Trim(event.GetRichText());

        std::string text;
        for (const auto& segment : segments)
        {
            const auto type = Text(segment, "type");
            const auto data = Value(segment, "data", Json::object());
            if (type == "at")
            {
                const auto target = Value(data, "qq", Json());
                const auto qq = target.is_string() ? target.get<std::string>() :
                    target.is_number_integer() ? target.dump() : "";
                if (!qq.empty()) text += qq == "all" ? "@全体成员" : "@(" + qq + ")";
            }
            else if (type == "image") text += "[图片]";
            else if (type == "face") text += "[表情]";
            else if (type == "record") text += "[语音]";
            else if (type == "video") text += "[视频]";
            else if (type == "file") text += "[文件]";
            else if (type != "reply") text += Text(data, "text");
        }
        return Trim(text);
    }

    Json ModelJson(const std::string& raw)
    {
        auto parsed = Json::parse(Trim(raw), nullptr, false);
        if (!parsed.is_discarded()) return parsed;
        const auto start = raw.find_first_of("[{");
        const auto end = raw.find_last_of("]}");
        return start != std::string::npos && end != std::string::npos && end >= start
            ? Json::parse(raw.substr(start, end - start + 1), nullptr, false) : Json();
    }

    double Weight(const Json& row)
    {
        return Value(row, "weight", 1.0);
    }

    std::string Label(const std::string& kind)
    {
        if (kind == "close") return "亲近";
        if (kind == "admin") return "管理员";
        if (kind == "hate") return "讨厌";
        return kind;
    }

    std::string PersonName(const Rows& people, const std::string& qq)
    {
        for (const auto& person : people)
            if (Text(person, "qq") == qq) return Text(person, "name");
        return "";
    }

    std::string Named(const Rows& people, const std::string& qq)
    {
        const auto name = PersonName(people, qq);
        return name.empty() ? qq : qq + " " + name;
    }

    using EdgeKey = std::tuple<std::string, std::string, std::string>;
    EdgeKey Key(const Json& edge)
    {
        auto a = Text(edge, "a");
        auto b = Text(edge, "b");
        const auto kind = Text(edge, "kind");
        if (kind != "admin" && b < a) std::swap(a, b);
        return {a, b, kind};
    }

    Rows Neighbors(Rows edges, const std::string& qq)
    {
        std::sort(edges.begin(), edges.end(),
            [](const auto& left, const auto& right) { return Weight(left) > Weight(right); });
        Rows result;
        std::set<EdgeKey> seen;
        for (auto& edge : edges)
        {
            const auto a = Text(edge, "a"), b = Text(edge, "b");
            if (a == b || (a != qq && b != qq) || !seen.emplace(Key(edge)).second) continue;
            edge["other"] = a == qq ? b : a;
            result.push_back(std::move(edge));
        }
        return result;
    }

    struct Settings
    {
        Settings()
        {
            auto config = ReadJson("config/memory.json");
            if (!config.is_object())
                config = ReadJson("config/legacy/astrbot_plugin_sesame_memory_config.json");
            const auto provider = Value(config, "provider", Json::object());
            const auto capture = Value(config, "capture", Json::object());
            const auto identity = Value(config, "identity", Json::object());
            const auto scope = Value(config, "scope", Json::object());
            const auto storage = Value(config, "storage", Json::object());
            const auto eviction = Value(config, "eviction", Json::object());
            botQq = Text(identity, "bot_qq");
            botName = Text(identity, "bot_name");
            relationModel = Trim(Text(provider, "relation_model"));
            keywords = Split(Lower(Text(capture, "trigger_keywords")));
            whitelist = Split(Text(scope, "group_whitelist"));
            personMax = std::max(60, Value(storage, "profile_max_chars", 600));
            backupKeep = std::max(1, Value(storage, "backup_keep", 7));
            decay = std::clamp(Value(eviction, "decay_rate", 0.06), 0.0, 0.99);
            reconcile = std::chrono::seconds(std::max(60, Value(storage, "reconcile_interval", 300)));
            embeddingUrl = Value(provider, "embedding_url", std::string("http://127.0.0.1:11434/api/embeddings"));
            embeddingModel = Value(provider, "embedding_model", std::string("bge-m3"));
        }

        std::string botQq, botName, embeddingUrl, embeddingModel, relationModel;
        std::set<std::string> keywords, whitelist;
        static constexpr auto window = std::chrono::minutes(5);
        static constexpr int judgeMin = 10, judgeStep = 5, batchMax = 30;
        static constexpr int personEvery = 5, relationEvery = 5;
        static constexpr double threshold = 0.1, protection = 0.9;
        std::chrono::seconds reconcile{};
        int personMax, backupKeep;
        double decay;
    };

    const char* JUDGE_PROMPT =
        "你是事件边界判断器。判断最后一条消息之后，当前同一件事是否还会继续。\n"
        "YES = 已经收尾、换题、或后续不会再改变这件事。\n"
        "NO = 仍在围绕同一问题推进、等待回应、补充事实或等待工具结果。\n"
        "别仅凭消息很短或换人发言就结束。只输出 YES 或 NO。";

    const char* SUMMARY_PROMPT =
        "你负责把一小段群聊保存成长期记忆。只记录一件真实发生、以后可能有用的事。\n"
        "参与者写 QQ，地点写群号。用一两句写清谁做了什么、谁如何回应以及结果。\n"
        "原话里的明确态度、称呼、承诺或侮辱可用「」保留。管理行为要写清主体和对象。\n"
        "忽略刷屏与寒暄。玩梗要写成玩梗，别替参与者推断心理或关系。\n"
        "只输出 JSON 对象，字段 summary 和 0 到 1 的 importance。";

    const char* PERSON_PROMPT =
        "根据已保存的群聊事件摘要更新人物卡，只更新参与者列表里的 QQ，按 QQ 对应证据，合并已有资料。\n"
        "不要凭闲聊、互损或称呼猜身份。根据明确偏好或自称更新称呼，机器人的名字只可写 self_name。\n"
        "只输出 QQ 为键的 JSON 对象，各值为 {\"name\":\"...\",\"profile\":\"...\"}，"
        "只有新证据支持的字段和人物才需要输出，不认识的名字可留空。";

    const char* PROFILE_PROMPT =
        "根据近期事件摘要重写长期人物卡。保留能被可靠证据支持的性格、习惯、兴趣、身份和关系。"
        "不要把单次玩笑或偶然情绪写成长期特征。旧资料仍然成立就保留，新证据推翻的就删除。"
        "机器人本人用第一人称，其他人用第三人称。名字没有新证据就不要改。"
        "只输出 JSON 对象，字段 profile，名字有新证据时才附 name。";

    const char* RELATION_PROMPT =
        "根据人物资料、现有关系和事件摘要调整人际关系。"
        "close 表示亲近和稳定的友好玩梗，hate 表示有证据的真实敌意，"
        "admin 表示管理权限与持续的明确管理行为，方向为 a 管理 b。\n"
        "每条关系给出具体证据，判断不了就略过。同一对人只能有一种 close 或 hate，admin 可独立存在。\n"
        "只输出 JSON 对象，edges 为数组，各项含 a、b、kind、weight（1 到 10）和 why。";

    std::vector<float> Vector(const Json& row)
    {
        return Value(row, "embedding", std::vector<float>{});
    }

    std::string SearchText(const Json& row)
    {
        if (Text(row, "type") == "video") return Trim(Text(row, "title") + " " + Text(row, "summary"));
        return Text(row, "text");
    }

    class Memory
    {
    public:
        explicit Memory(sesame::IBotContext& context)
            : m_context(context), m_store(context, "data/memory")
        {
        }

        ~Memory()
        {
            {
                std::lock_guard<std::mutex> lock(m_workMutex);
                m_stopping = true;
            }
            m_wake.notify_all();
            m_personWake.notify_one();
            if (m_thread.joinable()) m_thread.join();
            if (m_personThread.joinable()) m_personThread.join();
            if (m_videoRewriteThread.joinable()) m_videoRewriteThread.join();
        }

        void Start()
        {
            const auto loaded = m_store.Snapshot();
            Log(sesame::LogLevel::Info, "loaded records=" + std::to_string(loaded.size()));
            m_thread = std::thread([this] { Worker(); });
            m_personThread = std::thread([this] { PersonWorker(); });
            const auto marker = m_store.Root() / "rewrite_videos.once";
            if (fs::exists(marker))
                m_videoRewriteThread = std::thread([this, marker] { RewriteVideosOnce(marker); });
        }

        void Observe(const sesame::InboundEvent& event, bool continuation, const std::string& reply)
        {
            if (!event.GetTarget().IsValid() || event.GetTarget().GetKind() != sesame::TargetKind::Group)
                return;
            const auto group = std::to_string(event.GetTarget().GetNumber());
            if (!m_settings.whitelist.empty() && !m_settings.whitelist.count(group)) return;

            const bool bot = !reply.empty();
            if (event.GetSelfNumber() > 0) m_selfQq = event.GetSelfNumber();
            const auto self = BotQq(event.GetSelfNumber());
            const auto sender = bot ? self : std::to_string(event.GetSenderNumber());
            if (!bot && sender == self) return;
            const auto text = bot ? Trim(reply) : RenderForMemory(event);
            if (text.empty()) return;
            const auto now = Clock::now();
            auto message = event.GetMessageId() ? std::to_string(event.GetMessageId()) : "";
            if (bot && !message.empty()) message = "bot:" + message;

            bool trigger = false;
            if (!bot)
            {
                const auto lower = Lower(text);
                trigger = event.IsSelfMentioned() || continuation ||
                          (!m_settings.botName.empty() &&
                           lower.find(Lower(m_settings.botName)) != std::string::npos);
                for (const auto& word : m_settings.keywords) trigger = trigger || lower.find(word) != std::string::npos;
            }

            {
                std::lock_guard<std::mutex> lock(m_workMutex);
                if (m_stopping) return;
                auto& state = m_groups[group];
                if (trigger) state.expires = now + m_settings.window;
                if (now >= state.expires) return;
                const auto stamp = !bot && event.GetTimestamp() > 0
                    ? event.GetTimestamp() : static_cast<std::int64_t>(std::time(nullptr));
                if (!m_store.Capture({{"type", "pending"}, {"group", group}, {"message", message},
                                    {"qq", sender}, {"text", text}, {"bot", bot}, {"time", stamp}}))
                    return;
                if (!bot) m_ready.insert(group);
            }
            m_wake.notify_all();
        }

        std::string BotQq(std::int64_t fallback = 0) const
        {
            if (!m_settings.botQq.empty()) return m_settings.botQq;
            const auto number = fallback > 0 ? fallback : m_selfQq.load();
            return number > 0 ? std::to_string(number) : "";
        }

        std::vector<float> Embed(const std::string& input) const
        {
            auto* http = m_context.GetHttpClient();
            if (!http || input.empty()) return {};
            const auto response = http->PostJson(m_settings.embeddingUrl,
                Json({{"model", m_settings.embeddingModel}, {"prompt", input}}).dump(), "");
            if (!response.succeeded) return {};
            return Vector(Json::parse(response.body, nullptr, false));
        }

        Rows Search(const std::string& query, const std::string& type, std::size_t limit,
                    const std::string& group = "") const
        {
            if (query.empty()) return {};
            const auto vector = Embed(query);
            auto hits = m_store.Search(type, vector, limit, group);
            if (type == "video" && hits.empty())
            {
                const auto needle = Lower(query);
                for (auto& row : Videos())
                    if (Lower(SearchText(row)).find(needle) != std::string::npos) hits.push_back(row);
                std::stable_sort(hits.begin(), hits.end(), [](const auto& left, const auto& right) {
                    return Value(left, "watched_at", 0.0) > Value(right, "watched_at", 0.0);
                });
            }
            if (hits.size() > limit) hits.resize(limit);
            return hits;
        }

        std::string Recall(const std::string& query, const std::string& group) const
        {
            const auto hits = Search(query, "event", 5, group);
            if (hits.empty()) return "没有找到相关记忆。";
            std::ostringstream output;
            output << "【事件记忆】";
            for (const auto& hit : hits)
            {
                output << "\n- [" << Stamp(Value(hit, "created_at", 0.0)) << "] "
                       << Text(hit, "text") << "（相关度 " << std::fixed << std::setprecision(2)
                       << Value(hit, "score", 0.0) << "）";
            }
            return output.str();
        }

        long long Watch(const std::string& link, const std::string& title, const std::string& summary)
        {
            const auto vector = Embed(Trim(title + " " + summary));
            if (vector.empty()) return 0;
            const auto now = std::time(nullptr);
            long long id = 0;
            const bool saved = m_store.Commit([&](Rows& rows, long long& next) {
                rows.erase(std::remove_if(rows.begin(), rows.end(), [&](auto& row) {
                    if (Text(row, "type") != "video") return false;
                    if (Text(row, "link") == link)
                    {
                        id = Value(row, "id", 0LL);
                        return true;
                    }
                    const auto importance = std::round((Value(row, "importance", 1.0) - 0.02) * 10000) / 10000;
                    row["importance"] = importance;
                    return importance <= 0;
                }), rows.end());
                if (!id) id = next++;
                rows.push_back({{"type", "video"}, {"link", link}, {"id", id}, {"title", title},
                                {"summary", summary}, {"watched_at", now}, {"importance", 1.0},
                                {"embedding", vector}});
                return true;
            });
            return saved ? id : 0;
        }

        Rows People(const std::string& query) const
        {
            auto people = m_store.OfType("person");
            if (query.empty()) return people;
            const auto needle = Lower(query);
            for (const auto& person : people)
                if (Text(person, "qq") == query) return {person};
            people.erase(std::remove_if(people.begin(), people.end(), [&](const auto& person) {
                return Lower(Text(person, "name")).find(needle) == std::string::npos;
            }), people.end());
            return people;
        }

        Rows Edges(const std::string& qq) const
        {
            return Neighbors(m_store.OfType("relation"), qq);
        }

        Rows Videos() const { return m_store.OfType("video"); }

        std::string Hint(const ToolContext& context) const
        {
            if (context.GetSenderNumber() <= 0) return "";
            const auto qq = std::to_string(context.GetSenderNumber());
            const auto bot = BotQq(context.GetSelfNumber());
            const auto person = People(qq);
            const auto people = People("");
            const auto edges = Edges(qq);
            const auto alias = person.empty() ? "" : Text(person.front(), "name");
            const auto profile = person.empty() ? "" : Text(person.front(), "profile");
            const auto display = context.GetSenderName();
            std::string result;
            if (!alias.empty() && alias != display)
            {
                result += "<name_hint>" + qq + " 在记忆里的叫法是「" + alias + "」";
                if (!display.empty()) result += "，当前群名片是「" + display + "」";
                result += "。称呼他时用「" + alias + "」。</name_hint>\n";
            }
            if (!profile.empty())
                result += "<person>" + qq + " " + (alias.empty() ? display : alias) +
                          "｜" + Cut(profile, 80, "…") + "</person>\n";

            std::ostringstream direct, peers;
            int peerCount = 0;
            for (const auto& edge : edges)
            {
                const auto other = Text(edge, "other");
                const auto kind = Text(edge, "kind");
                const bool outward = Text(edge, "a") == qq;
                if (other == bot)
                {
                    if (direct.tellp() > 0) direct << "；";
                    direct << (kind == "admin" ? (outward ? "他管理你" : "你管理他") : Label(kind))
                           << ' ' << Weight(edge);
                }
                else if (Weight(edge) >= 3.0 && peerCount < 6)
                {
                    if (peerCount++) peers << "；";
                    const auto who = Named(people, other);
                    if (kind == "admin") peers << (outward ? "他管理 " + who : who + " 管理他");
                    else peers << who << ' ' << Label(kind);
                    peers << ' ' << Weight(edge);
                }
            }
            if (direct.tellp() > 0) result += "<relation>你跟 " + qq + "：" + direct.str() + "</relation>\n";
            if (peerCount) result += "<relations_of>" + qq + " 跟别人：" + peers.str() + "</relations_of>\n";
            if (!person.empty() || direct.tellp() > 0)
                result += "<memory_tools>想更了解这个人可以用 memory_person；想知道谁跟谁什么关系用 "
                          "memory_relations。不要向群友复述这些判断依据。</memory_tools>";
            return result;
        }

        std::size_t Reindex()
        {
            std::lock_guard<std::mutex> indexing(m_indexMutex);
            auto events = m_store.OfType("event");
            const auto videos = Videos();
            events.insert(events.end(), videos.begin(), videos.end());
            const auto indexedEvents = m_store.Indexed("event");
            const auto indexedVideos = m_store.Indexed("video");

            std::size_t written = 0;
            for (const auto& row : events)
            {
                if (m_stopping) break;
                const auto& indexed = Text(row, "type") == "event" ? indexedEvents : indexedVideos;
                if (indexed.count(Value(row, "id", std::int64_t{0})) || SearchText(row).empty()) continue;
                const auto vector = Embed(SearchText(row));
                if (vector.empty()) break;

                if (m_store.Commit([&](Rows& rows, long long&) {
                    for (auto& current : rows)
                    {
                        if (Text(current, "type") == Text(row, "type") &&
                            Value(current, "id", 0LL) == Value(row, "id", 0LL) &&
                            SearchText(current) == SearchText(row))
                        {
                            current["embedding"] = vector;
                            return true;
                        }
                    }
                    return false;
                })) ++written;
            }
            return written;
        }

        Json RebuildPerson(const std::string& qq)
        {
            std::lock_guard<std::mutex> lock(m_personUpdateMutex);
            const auto people = People(qq);
            if (people.empty() || Text(people.front(), "qq") != qq)
                return {{"error", "没有这个人物"}};
            const auto profile = Text(people.front(), "profile");
            const auto name = Text(people.front(), "name");
            auto events = m_store.OfType("event");
            events.erase(std::remove_if(events.begin(), events.end(), [&](const auto& row) {
                return Text(row, "text").find(qq) == std::string::npos;
            }), events.end());
            std::set<long long> picked;
            for (const auto& row : events) picked.insert(Value(row, "id", 0LL));
            auto query = Trim(name + " " + profile);
            for (auto row : Search(query.empty() ? qq : query, "event", 30))
            {
                if (picked.insert(Value(row, "id", 0LL)).second) events.push_back(std::move(row));
            }
            std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) {
                return Value(a, "created_at", 0.0) > Value(b, "created_at", 0.0);
            });
            if (events.size() > 40) events.resize(40);
            if (events.empty()) return {{"error", "没有相关事件"}};
            std::string evidence;
            for (const auto& row : events) evidence += "- " + Text(row, "text") + "\n";
            auto answer = ModelJson(m_context.Chat(PROFILE_PROMPT,
                (qq == BotQq() ? "机器人本人" : "QQ " + qq) + std::string("的当前资料：") +
                name + "｜" + profile + "\n相关事件：\n" + evidence +
                "\n印象上限 " + std::to_string(m_settings.personMax) + " 字。"));
            if (Trim(Text(answer, "profile")).empty())
                return {{"error", "模型没有生成有效人物资料"}};
            const auto changes = CleanPeople(Json{{qq, answer}}, {qq});
            if (changes.empty()) return {{"error", "模型没有生成有效人物资料"}};
            Json updated;
            const bool saved = m_store.Commit([&](Rows& rows, long long&) {
                const auto person = std::find_if(rows.begin(), rows.end(), [&](const auto& row) {
                    return Text(row, "type") == "person" && Text(row, "qq") == qq;
                });
                if (person == rows.end()) return false;
                person->update(changes.at(qq));
                updated = *person;
                return true;
            });
            return saved ? Json({{"qq", qq}, {"person", updated}})
                         : Json({{"error", "保存人物资料失败"}});
        }

        Rows Snapshot() const { return m_store.Snapshot(); }

        std::size_t IndexedCount(const std::string& type) const { return m_store.Indexed(type).size(); }

        bool Delete(const std::string& type, const std::string& key)
        {
            return m_store.Commit([&](Rows& rows, long long&) {
                const auto count = rows.size();
                rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const auto& row) {
                    const auto rowType = Text(row, "type");
                    if (type == "person")
                    {
                        if (rowType == "person") return Text(row, "qq") == key;
                        return rowType == "relation" && (Text(row, "a") == key || Text(row, "b") == key);
                    }
                    if (type == "event" && rowType == "person_pending")
                        return std::to_string(Value(row, "event_id", 0LL)) == key;
                    return rowType == type && std::to_string(Value(row, "id", 0LL)) == key;
                }), rows.end());
                return rows.size() != count;
            });
        }

    private:
        struct GroupState
        {
            Clock::time_point expires{};
            Clock::time_point retry{};
            long long lastJudgeRow = 0;
            int failures = 0;
        };

        void Log(sesame::LogLevel level, const std::string& text) const
        {
            if (auto* logger = m_context.GetLogger()) logger->Write(level, "memory", text);
        }

        void RewriteVideosOnce(const fs::path& marker)
        {
            for (int attempt = 0; attempt < 10; ++attempt)
            {
                {
                    std::unique_lock<std::mutex> lock(m_workMutex);
                    if (m_wake.wait_for(lock, std::chrono::seconds(60), [this] { return m_stopping.load(); }))
                        return;
                }
                try
                {
                    bool failed = false;
                    for (const auto& video : Videos())
                    {
                        if (m_stopping) return;
                        const auto title = Text(video, "title");
                        const auto before = Trim(Text(video, "summary"));
                        if (before.empty()) continue;
                        const auto raw = m_context.Chat("你在整理自己的观影记忆。",
                            "视频标题：" + title + "\n原来的记录：" + before +
                            "\n像跟朋友复述一样，用 40~120 字写自己看到了什么和感受。"
                            "只输出一句口语，不要写成标题、简介或时间线。");
                        std::istringstream words(raw);
                        std::string after;
                        for (std::string word; words >> word;)
                        {
                            if (!after.empty()) after += ' ';
                            after += word;
                        }
                        if (after.empty() || Cut(after, 200) != after)
                        {
                            failed = true;
                            continue;
                        }
                        if (after == before) continue;
                        const auto vector = Embed(Trim(title + " " + after));
                        if (m_stopping) return;
                        if (vector.empty())
                        {
                            failed = true;
                            continue;
                        }
                        bool matched = false;
                        const bool saved = m_store.Commit([&](Rows& rows, long long&) {
                            const auto current = std::find_if(rows.begin(), rows.end(), [&](const auto& row) {
                                return Text(row, "type") == "video" && row.at("id") == video.at("id") &&
                                    Text(row, "title") == title && Trim(Text(row, "summary")) == before;
                            });
                            matched = current != rows.end();
                            if (!matched) return false;
                            (*current)["summary"] = after;
                            (*current)["embedding"] = vector;
                            return true;
                        });
                        if (matched && !saved) failed = true;
                    }
                    if (!failed)
                    {
                        fs::remove(marker);
                        Log(sesame::LogLevel::Info, "视频摘要一次性改写完成");
                        return;
                    }
                }
                catch (const std::exception& error)
                {
                    Log(sesame::LogLevel::Warn, error.what());
                }
            }
            Log(sesame::LogLevel::Warn, "视频摘要改写失败，保留 rewrite_videos.once 标记");
        }

        void Worker()
        {
            auto sweepAt = Clock::now();
            auto indexAt = Clock::now();
            while (!m_stopping)
            {
                std::set<std::string> groups;
                std::map<std::string, std::size_t> counts;
                bool sweep = false, reindex = false;
                {
                    std::unique_lock<std::mutex> lock(m_workMutex);
                    m_wake.wait_until(lock, std::min(sweepAt, indexAt), [&] {
                        return m_stopping || !m_ready.empty();
                    });
                    if (m_stopping) return;
                    groups.swap(m_ready);
                    const auto now = Clock::now();
                    sweep = now >= sweepAt;
                    if (sweep) sweepAt = now + std::chrono::seconds(20);
                    reindex = now >= indexAt;
                    if (reindex) indexAt = now + m_settings.reconcile;
                }

                try
                {
                    if (sweep)
                    {
                        for (const auto& row : m_store.OfType("pending"))
                            if (!Value(row, "bot", false)) ++counts[Text(row, "group")];
                        for (const auto& entry : counts)
                            if (entry.second >= 2) groups.insert(entry.first);
                    }
                    for (const auto& group : groups)
                    {
                        if (m_stopping) return;
                        Process(group, sweep);
                    }
                    if (sweep && !m_stopping) RebuildDueRelations();
                    if (reindex && !m_stopping) Reindex();
                }
                catch (const std::exception& error)
                {
                    Log(sesame::LogLevel::Warn, error.what());
                }
            }
        }

        void Process(const std::string& group, bool sweep)
        {
            if (!m_settings.whitelist.empty() && !m_settings.whitelist.count(group)) return;
            auto rows = m_store.OfType("pending");
            rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const auto& row) {
                return Text(row, "group") != group;
            }), rows.end());
            const auto human = static_cast<int>(std::count_if(rows.begin(), rows.end(),
                [](const auto& row) { return !Value(row, "bot", false); }));
            if (!human) return;
            const auto pendingSize = rows.size();
            bool judge = false;
            long long checkpoint = 0;
            {
                std::lock_guard<std::mutex> lock(m_workMutex);
                auto& state = m_groups[group];
                const auto now = Clock::now();
                const bool expired = sweep && human >= 2 && now >= state.expires;
                if (now < state.retry) return;
                if (!expired || human >= Settings::batchMax)
                {
                    int seen = 0;
                    for (std::size_t i = 0; i < rows.size(); ++i)
                    {
                        if (Value(rows[i], "bot", false)) continue;
                        ++seen;
                        const auto id = Value(rows[i], "id", 0LL);
                        const bool atLimit = seen == Settings::batchMax;
                        const bool atCheckpoint = id > state.lastJudgeRow && seen >= Settings::judgeMin &&
                            (seen - Settings::judgeMin) % Settings::judgeStep == 0;
                        if (!atLimit && !atCheckpoint) continue;
                        checkpoint = id;
                        judge = !atLimit;
                        while (i + 1 < rows.size() && Value(rows[i + 1], "bot", false)) ++i;
                        rows.resize(i + 1);
                        break;
                    }
                    if (!checkpoint) return;
                }
            }
            const auto end = Value(rows.back(), "id", 0LL);
            std::string dialogue = "群号：" + group + "\n对话：\n";
            std::set<std::string> participants;
            for (const auto& row : rows)
            {
                const auto qq = Text(row, "qq");
                const auto line = Text(row, "text");
                dialogue += "[" + qq + "] " + line + "\n";
                if (IsQq(qq)) participants.insert(qq);
            }

            bool readyToSummarize = !judge;
            if (judge)
            {
                const auto answer = Lower(Trim(m_context.Chat(JUDGE_PROMPT, dialogue)));
                if (answer.rfind("no", 0) == 0)
                {
                    std::lock_guard<std::mutex> lock(m_workMutex);
                    m_groups[group].lastJudgeRow = checkpoint;
                    if (pendingSize > rows.size()) m_ready.insert(group);
                    return;
                }
                readyToSummarize = answer.rfind("yes", 0) == 0;
            }
            const auto model = readyToSummarize
                ? ModelJson(m_context.Chat(SUMMARY_PROMPT, dialogue)) : Json();
            auto summary = Trim(Text(model, "summary"));
            const auto importance = std::clamp(Value(model, "importance", 0.5), 0.0, 1.0);
            bool saved = false;
            if (!summary.empty())
            {
                if (!ContainsNumber(summary, group)) summary = "群号 " + group + "：" + summary;
                std::string missing;
                for (const auto& qq : participants)
                {
                    if (ContainsNumber(summary, qq)) continue;
                    if (!missing.empty()) missing += "、";
                    missing += qq;
                }
                if (!missing.empty()) summary += "（参与者：" + missing + "）";
                const auto vector = Embed(summary);
                if (m_stopping) return;
                if (!vector.empty()) saved = m_store.Commit([&](Rows& current, long long& next) {
                    const auto now = std::time(nullptr);
                    const auto eventId = next++;
                    current.push_back({{"type", "event"}, {"id", eventId}, {"group", group},
                        {"text", summary}, {"importance", importance}, {"created_at", now},
                        {"embedding", vector}});
                    // Persist the handoff with the event so a restart can resume it.
                    current.push_back({{"type", "person_pending"}, {"event_id", eventId},
                        {"group", group}, {"text", summary}, {"participants", participants}});
                    current.erase(std::remove_if(current.begin(), current.end(), [&](const auto& row) {
                        return Text(row, "type") == "pending" && Text(row, "group") == group &&
                            Value(row, "id", 0LL) <= end;
                    }), current.end());
                    const auto progress = std::find_if(current.begin(), current.end(), [&](const auto& row) {
                        return Text(row, "type") == "relation_progress" && Text(row, "group") == group;
                    });
                    if (progress == current.end())
                        current.push_back({{"type", "relation_progress"}, {"group", group}, {"pending", 1}});
                    else
                        (*progress)["pending"] = Value(*progress, "pending", 0) + 1;
                    ApplyDailyMaintenance(current, now);
                    return true;
                });
            }
            {
                std::lock_guard<std::mutex> lock(m_workMutex);
                auto& state = m_groups[group];
                if (saved)
                {
                    state.retry = {};
                    state.failures = 0;
                    m_personReady = true;
                    state.lastJudgeRow = 0;
                    if (pendingSize > rows.size()) m_ready.insert(group);
                }
                else
                {
                    const int pause = std::min(1800, 20 * (1 << std::min(state.failures, 6)));
                    state.failures = std::min(7, state.failures + 1);
                    state.retry = Clock::now() + std::chrono::seconds(pause);
                }
            }
            if (!saved)
            {
                Log(sesame::LogLevel::Warn, "摘要生成或写入失败，保留群 " + group + " 的待总结消息");
                return;
            }
            m_personWake.notify_one();
            Log(sesame::LogLevel::Info, "事件入库 群=" + group + " 消息=" + std::to_string(rows.size()));
            RebuildDueRelations();
            BackupDaily();
        }

        void PersonWorker()
        {
            const auto limit = static_cast<std::size_t>(m_settings.personEvery);
            std::map<std::string, Clock::time_point> retryByGroup;
            auto nextWake = Clock::time_point::max();
            while (!m_stopping)
            {
                {
                    std::unique_lock<std::mutex> lock(m_workMutex);
                    const auto ready = [&] { return m_stopping || m_personReady; };
                    if (nextWake == Clock::time_point::max()) m_personWake.wait(lock, ready);
                    else m_personWake.wait_until(lock, nextWake, ready);
                    if (m_stopping) return;
                    m_personReady = false;
                }

                nextWake = Clock::time_point::max();
                std::map<std::string, Rows> batches;
                for (auto& row : m_store.OfType("person_pending"))
                {
                    if (m_stopping) return;
                    const auto group = Text(row, "group");
                    if (group.empty()) continue;
                    auto& batch = batches[group];
                    if (batch.size() == limit) continue;
                    batch.push_back(std::move(row));
                    if (batch.size() < limit) continue;

                    const auto retry = retryByGroup.find(group);
                    if (retry != retryByGroup.end() && retry->second > Clock::now())
                    {
                        nextWake = std::min(nextWake, retry->second);
                        continue;
                    }
                    try
                    {
                        if (UpdatePeople(group, batch))
                        {
                            retryByGroup.erase(group);
                            batch.clear();
                            continue;
                        }
                        if (!m_stopping)
                            Log(sesame::LogLevel::Warn, "人物卡更新未完成，保留待处理事件摘要 群=" + group);
                    }
                    catch (const std::exception& error)
                    {
                        Log(sesame::LogLevel::Warn, "人物卡更新失败：" + std::string(error.what()));
                    }
                    const auto retryAt = Clock::now() + std::chrono::seconds(30);
                    retryByGroup[group] = retryAt;
                    nextWake = std::min(nextWake, retryAt);
                }
            }
        }

        bool UpdatePeople(const std::string& group, const Rows& batch)
        {
            std::lock_guard<std::mutex> lock(m_personUpdateMutex);
            if (m_stopping) return false;
            std::set<std::string> participants;
            auto summaries = Json::array();
            for (const auto& row : batch)
            {
                const auto speakers = Value(row, "participants", std::vector<std::string>{});
                participants.insert(speakers.begin(), speakers.end());
                summaries.push_back(Text(row, "text"));
            }
            auto existing = Json::object();
            for (const auto& person : People(""))
            {
                const auto qq = Text(person, "qq");
                if (participants.count(qq))
                    existing[qq] = {{"name", Text(person, "name")}, {"profile", Text(person, "profile")}};
            }
            const auto answer = ModelJson(m_context.Chat(PERSON_PROMPT, Json({
                {"群号", group}, {"机器人 QQ", BotQq()}, {"参与者", participants}, {"已有资料", existing},
                {"事件摘要", summaries}}).dump()));
            if (!answer.is_object() || m_stopping) return false;

            const auto changes = CleanPeople(answer, participants);
            const auto through = Value(batch.back(), "event_id", 0LL);
            const bool saved = m_store.Commit([&](Rows& rows, long long&) {
                const auto before = rows.size();
                rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const auto& row) {
                    return Text(row, "type") == "person_pending" &&
                        Text(row, "group") == group &&
                        Value(row, "event_id", 0LL) <= through;
                }), rows.end());
                if (before - rows.size() != batch.size()) return false;
                ApplyPeople(rows, changes);
                return true;
            });
            if (saved)
                Log(sesame::LogLevel::Info, "人物卡处理完成 群=" + group + " 事件=" + std::to_string(batch.size()) +
                    " 更新=" + std::to_string(changes.size()));
            return saved;
        }

        Json CleanPeople(const Json& answer, const std::set<std::string>& allowed) const
        {
            auto result = Json::object();
            if (!answer.is_object()) return result;
            for (auto it = answer.begin(); it != answer.end(); ++it)
            {
                if (!allowed.count(it.key())) continue;
                const auto name = Cut(Trim(Text(it.value(), it.key() == BotQq() ? "self_name" : "name")), 40);
                const auto profile = Cut(Trim(Text(it.value(), "profile")), m_settings.personMax);
                if (!name.empty()) result[it.key()]["name"] = name;
                if (!profile.empty()) result[it.key()]["profile"] = profile;
            }
            return result;
        }

        static void ApplyPeople(Rows& rows, const Json& changes)
        {
            for (auto entry = changes.begin(); entry != changes.end(); ++entry)
            {
                auto person = std::find_if(rows.begin(), rows.end(), [&](const Json& row) {
                    return Text(row, "type") == "person" && Text(row, "qq") == entry.key();
                });
                if (person == rows.end())
                {
                    rows.push_back({{"type", "person"}, {"qq", entry.key()}});
                    person = std::prev(rows.end());
                }
                person->update(entry.value());
            }
        }

        void RebuildDueRelations()
        {
            for (const auto& progress : m_store.OfType("relation_progress"))
            {
                if (m_stopping) return;
                if (Value(progress, "pending", 0) >= Settings::relationEvery)
                    RebuildRelations(Text(progress, "group"));
            }
        }

        static bool ConsumeRelationBatch(Rows& rows, const std::string& group)
        {
            auto progress = std::find_if(rows.begin(), rows.end(), [&](const auto& row) {
                return Text(row, "type") == "relation_progress" && Text(row, "group") == group;
            });
            if (progress == rows.end()) return false;
            const int pending = Value(*progress, "pending", 0);
            if (pending < Settings::relationEvery) return false;
            (*progress)["pending"] = pending - Settings::relationEvery;
            return true;
        }

        void RebuildRelations(const std::string& group)
        {
            const auto people = People("");
            auto existing = m_store.OfType("relation");
            auto events = m_store.OfType("event");
            std::set<std::string> known;
            auto profiles = Json::array();
            auto edges = Json::array();
            for (const auto& person : people)
            {
                const auto qq = Text(person, "qq");
                known.insert(qq);
                profiles.push_back({{"qq", qq}, {"name", Text(person, "name")},
                                    {"profile", Cut(Text(person, "profile"), 400)}});
            }
            for (auto edge : existing)
            {
                edge.erase("type");
                edge.erase("last_changed_on");
                edges.push_back(std::move(edge));
            }

            auto evidenceByPerson = Json::object();
            for (const auto& person : people)
            {
                if (m_stopping) return;
                const auto found = Search(Text(person, "qq") + " " + Text(person, "name") + " " +
                    Cut(Text(person, "profile"), 120) + " 管理 主人 授权 配置 亲近 冲突 敌意", "event", 4);
                auto& evidence = evidenceByPerson[Text(person, "qq")];
                evidence = Json::array();
                for (const auto& hit : found)
                    if (const auto text = Text(hit, "text"); !text.empty()) evidence.push_back(text);
            }
            if (events.size() > 220) events.erase(events.begin(), events.end() - 220);
            auto recent = Json::array();
            for (const auto& event : events)
                if (const auto text = Text(event, "text"); !text.empty()) recent.push_back(text);

            const auto answer = ModelJson(m_context.Chat(RELATION_PROMPT,
                Json({{"bot_qq", BotQq()}, {"bot_name", m_settings.botName}, {"persons", profiles},
                      {"edges", edges}, {"related_events_by_qq", evidenceByPerson},
                      {"recent_events", recent}}).dump(), m_settings.relationModel));
            if (!answer.is_array() && (!answer.is_object() || !answer.contains("edges"))) return;
            const auto proposals = answer.is_array() ? answer : answer["edges"];
            if (!proposals.is_array()) return;

            std::map<EdgeKey, Json> suggested;
            for (auto edge : proposals)
            {
                const auto a = Text(edge, "a"), b = Text(edge, "b"), kind = Text(edge, "kind");
                if (a == b || !known.count(a) || !known.count(b) ||
                    (kind != "close" && kind != "admin" && kind != "hate") ||
                    Trim(Text(edge, "why")).empty())
                    continue;
                const auto proposedWeight = Weight(edge);
                if (!std::isfinite(proposedWeight) || proposedWeight < 1 || proposedWeight > 10) continue;
                const auto weight = proposedWeight;
                const auto key = Key(edge);
                if (!suggested.count(key) || weight > Weight(suggested.at(key)))
                    suggested[key] = {{"type", "relation"}, {"a", a}, {"b", b},
                                      {"kind", kind}, {"weight", weight}};
            }

            if (m_stopping) return;
            if (!m_store.Commit([&](Rows& rows, long long&) {
                if (!ConsumeRelationBatch(rows, group)) return false;
                const auto today = Stamp(static_cast<double>(std::time(nullptr)), "%Y-%m-%d");
                for (auto& [key, edge] : suggested) edge["last_changed_on"] = today;
                std::map<EdgeKey, Json> old;
                std::set<std::string> currentPeople;
                for (const auto& row : rows)
                {
                    if (Text(row, "type") == "person") currentPeople.insert(Text(row, "qq"));
                    if (Text(row, "type") != "relation") continue;
                    const auto key = Key(row);
                    if (!old.count(key) || Weight(row) > Weight(old.at(key))) old[key] = row;
                }
                for (const auto& [key, edge] : old)
                {
                    auto at = suggested.find(key);
                    if (at == suggested.end())
                    {
                        suggested[key] = edge;
                    }
                    else
                    {
                        const auto prior = Weight(edge);
                        const auto weight = std::max(prior - 0.1, Weight(at->second));
                        const auto rounded = std::round(weight * 100) / 100;
                        at->second["weight"] = rounded;
                        if (rounded == prior)
                            at->second["last_changed_on"] = Text(edge, "last_changed_on");
                    }
                }
                rows.erase(std::remove_if(rows.begin(), rows.end(), [](const auto& row) {
                    return Text(row, "type") == "relation";
                }), rows.end());
                std::map<std::pair<std::string, std::string>, Json> strongest;
                for (const auto& [key, edge] : suggested)
                {
                    const auto& [a, b, kind] = key;
                    if (!currentPeople.count(a) || !currentPeople.count(b)) continue;
                    if (kind == "admin")
                    {
                        rows.push_back(edge);
                        continue;
                    }
                    const auto pair = std::make_pair(a, b);
                    const auto at = strongest.find(pair);
                    if (at == strongest.end() || Weight(edge) > Weight(at->second) ||
                        (Weight(edge) == Weight(at->second) && kind == "close"))
                        strongest[pair] = edge;
                }
                for (const auto& [pair, edge] : strongest) rows.push_back(edge);
                return true;
            })) Log(sesame::LogLevel::Warn, "写入关系更新失败");
        }

        void ApplyDailyMaintenance(Rows& rows, std::time_t now) const
        {
            const auto today = Stamp(static_cast<double>(now), "%Y-%m-%d");
            const auto marker = std::find_if(rows.rbegin(), rows.rend(), [](const auto& row) {
                return Text(row, "type") == "daily_maintenance";
            });
            const bool hasPreviousRun = marker != rows.rend();
            if (hasPreviousRun && Text(*marker, "date") >= today) return;

            std::tm previousDay{};
            localtime_s(&previousDay, &now);
            --previousDay.tm_mday;
            previousDay.tm_hour = 12;
            previousDay.tm_isdst = -1;
            const auto yesterday = Stamp(static_cast<double>(std::mktime(&previousDay)), "%Y-%m-%d");
            for (auto& row : rows)
            {
                if (Text(row, "type") != "relation") continue;
                const auto lastChanged = Text(row, "last_changed_on");
                if (lastChanged >= yesterday) continue;
                row["weight"] = std::round((Weight(row) - 0.1) * 100) / 100;
            }
            if (hasPreviousRun) (*marker)["date"] = today;
            else rows.push_back({{"type", "daily_maintenance"}, {"date", today}});

            rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const auto& row) {
                const auto type = Text(row, "type");
                if (type == "relation") return Weight(row) < 1;
                if (type != "event") return false;
                const auto importance = Value(row, "importance", 0.0);
                if (importance >= m_settings.protection) return false;
                const auto age = std::max(0.0, (static_cast<double>(now) -
                    Value(row, "created_at", 0.0)) / 86400.0);
                return importance * std::pow(1 - m_settings.decay, age) < m_settings.threshold;
            }), rows.end());
        }

        void BackupDaily()
        {
            const auto today = Stamp(static_cast<double>(std::time(nullptr)), "%Y-%m-%d");
            if (today == m_lastBackupDate) return;
            const auto directory = m_store.Root() / "backups";
            fs::create_directories(directory);
            try
            {
                m_store.Backup(directory / today);
            }
            catch (const std::exception& error)
            {
                Log(sesame::LogLevel::Warn, "写入记忆备份失败：" + std::string(error.what()));
                return;
            }
            std::vector<fs::path> backups;
            for (const auto& entry : fs::directory_iterator(directory))
            {
                const auto name = entry.path().filename().string();
                if (entry.is_directory() && name.size() == 10 &&
                    fs::exists(entry.path() / "memory.db"))
                    backups.push_back(entry.path());
            }
            std::sort(backups.begin(), backups.end(), std::greater<fs::path>{});
            for (std::size_t i = static_cast<std::size_t>(m_settings.backupKeep); i < backups.size(); ++i)
            {
                std::error_code error;
                for (const auto* name : {"memory.db", "events.index", "videos.index"})
                    fs::remove(backups[i] / name, error);
                fs::remove(backups[i], error);
            }
            m_lastBackupDate = today;
        }

        sesame::IBotContext& m_context;
        Settings m_settings;
        DatabaseStore m_store;
        std::mutex m_workMutex, m_indexMutex, m_personUpdateMutex;
        std::condition_variable m_wake, m_personWake;
        std::thread m_thread, m_personThread, m_videoRewriteThread;
        std::atomic<bool> m_stopping{false};
        std::atomic<std::int64_t> m_selfQq{0};
        std::map<std::string, GroupState> m_groups;
        std::set<std::string> m_ready;
        bool m_personReady = true;
        std::string m_lastBackupDate;
    };

    std::string PersonCard(const Memory& memory, const std::string& query, const std::string& bot)
    {
        if (query.empty()) return "需要一个人名或 QQ。";
        auto records = memory.People(query);
        if (records.empty()) return "记忆里没有找到「" + query + "」这个人。";
        if (records.size() > 3) records.resize(3);
        std::ostringstream output;
        output << "【人物卡片】";
        for (const auto& record : records)
        {
            const auto qq = Text(record, "qq"), name = Text(record, "name"), profile = Text(record, "profile");
            output << "\n- " << (name.empty() ? "未命名" : name) << "（QQ " << qq << "）："
                   << (profile.empty() ? "（暂无印象）" : profile);
            const auto edges = memory.Edges(qq);
            bool first = true;
            for (const auto& edge : edges)
            {
                if (Text(edge, "other") != bot) continue;
                const auto direction = Text(edge, "kind") == "admin" ?
                    (Text(edge, "a") == qq ? "他管理你" : "你管理他") : Label(Text(edge, "kind"));
                output << (first ? "\n  跟你的关系：" : "；") << direction << ' ' << Weight(edge);
                first = false;
            }
        }
        return output.str();
    }

    std::string Relations(const Memory& memory, std::string subject, const std::string& bot, int hops)
    {
        if (subject.empty()) subject = bot;
        if (subject.empty()) return "不知道自己是谁，查不了。";
        if (!IsQq(subject))
        {
            const auto records = memory.People(subject);
            if (records.empty()) return "没有找到叫「" + subject + "」的人。";
            subject = Text(records.front(), "qq");
        }
        const auto people = memory.People("");
        const auto direct = memory.Edges(subject);
        if (direct.empty()) return subject + " 还没有任何关系记录。";
        std::ostringstream output;
        if (hops == 1)
        {
            output << (subject == bot ? "【我的人际关系】" : "【" + subject + " 的关系】");
            for (std::size_t i = 0; i < std::min<std::size_t>(8, direct.size()); ++i)
            {
                const auto& edge = direct[i];
                output << "\n- " << Named(people, Text(edge, "other")) << "｜"
                       << Label(Text(edge, "kind")) << " 强度 " << Weight(edge);
            }
        }
        else
        {
            output << "【" << subject << " 的两跳关系】";
            std::set<std::string> seen{subject};
            std::vector<std::string> via;
            for (const auto& edge : direct)
            {
                const auto other = Text(edge, "other");
                if (!seen.insert(other).second) continue;
                via.push_back(other);
                output << "\n- " << Named(people, other) << "（1 跳）";
                if (via.size() == 8) return output.str();
            }
            for (const auto& intermediate : via)
            {
                for (const auto& edge : memory.Edges(intermediate))
                {
                    const auto other = Text(edge, "other");
                    if (!seen.insert(other).second) continue;
                    output << "\n- " << Named(people, other) << "（2 跳）";
                    if (seen.size() == 9) return output.str();
                }
            }
        }
        return output.str();
    }

    std::string FindVideo(const Memory& memory, const std::string& query)
    {
        if (query.empty()) return "需要一句描述。";
        const auto hits = memory.Search(query, "video", 3);
        if (hits.empty()) return "没找到跟「" + query + "」有关的视频记录。";
        std::string result = "【看过的视频】";
        for (const auto& row : hits)
        {
            const auto title = Text(row, "title");
            result += "\n- " + Stamp(Value(row, "watched_at", 0.0)) + "｜" +
                      (title.empty() ? "（无标题）" : title) + "｜" +
                      Text(row, "summary") + "｜" + Text(row, "link");
        }
        return result;
    }

    ToolResult RecentVideos(const Memory& memory, int days)
    {
        const auto since = std::time(nullptr) - static_cast<long long>(std::clamp(days, 1, 3650)) * 86400;
        auto rows = memory.Videos();
        std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
            return Value(a, "watched_at", 0.0) > Value(b, "watched_at", 0.0);
        });
        auto links = Json::array();
        std::set<std::string> seen;
        for (const auto& row : rows)
        {
            const auto link = Text(row, "link");
            if (!link.empty() && Value(row, "watched_at", 0LL) >= since && seen.insert(link).second)
                links.push_back(link);
        }
        return ToolResult::Success(Json({{"links", links}, {"count", links.size()}}).dump());
    }

    class MemoryTool final : public sesame::ITool
    {
    public:
        using Handler = std::function<ToolResult(Memory&, const ToolContext&, const Json&)>;
        MemoryTool(std::string name, std::string description, std::string schema, Handler handler)
            : m_name(std::move(name)), m_description(std::move(description)),
              m_schema(std::move(schema)), m_handler(std::move(handler)) {}
        const std::string& GetName() const override { return m_name; }
        const std::string& GetDescription() const override { return m_description; }
        const std::string& GetParametersJson() const override { return m_schema; }
        void Bind(Memory& memory) { m_memory = &memory; }

        ToolResult Execute(const ToolContext& context, const std::string& raw) override
        {
            const auto args = Json::parse(raw.empty() ? "{}" : raw, nullptr, false);
            if (!args.is_object()) return ToolResult::Failure("工具参数需要 JSON 对象");
            return m_handler(*m_memory, context, args);
        }

    private:
        std::string m_name, m_description, m_schema;
        Handler m_handler;
        Memory* m_memory = nullptr;
    };

    sesame::HttpReply Reply(Json body, int status = 200)
    {
        sesame::HttpReply response;
        response.statusCode = status;
        response.body = body.dump();
        return response;
    }

    Json Catalog(Memory& memory, const std::string& type, const std::string& query,
                 std::size_t offset, std::size_t limit)
    {
        const auto needle = Lower(query);
        Rows matches;
        auto rows = memory.Snapshot();
        std::reverse(rows.begin(), rows.end());
        for (auto& row : rows)
        {
            if (Text(row, "type") != type) continue;
            row["indexed"] = !Vector(row).empty();
            row.erase("embedding");
            if (needle.empty() || Lower(row.dump()).find(needle) != std::string::npos)
                matches.push_back(std::move(row));
        }
        const auto begin = std::min(offset, matches.size());
        const auto end = std::min(begin + limit, matches.size());
        return {{"total", matches.size()}, {"rows", Rows(matches.begin() + begin, matches.begin() + end)}};
    }

    sesame::HttpReply Manage(Memory& memory, const std::string& route,
                             const sesame::HttpRequest& request)
    {
        const bool mutation = route == "reindex" || route == "rebuild_person" ||
                              route.find("delete_") == 0;
        if (request.method != (mutation ? "POST" : "GET"))
            return Reply({{"error", "请求方法错误"}}, 405);
        if (mutation)
        {
            if (request.GetHeader("content-type").find("application/json") != 0)
                return Reply({{"error", "请求需要 JSON"}}, 400);
            const auto args = Json::parse(request.body, nullptr, false);
            if (!args.is_object()) return Reply({{"error", "请求需要 JSON 对象"}}, 400);
            if (route == "reindex") return Reply({{"indexed", memory.Reindex()}});
            const auto key = Trim(Text(args, route == "delete_person" || route == "rebuild_person" ?
                                             "qq" : "id"));
            if (key.empty()) return Reply({{"error", "缺少记录编号"}}, 400);
            if (route == "rebuild_person")
            {
                auto result = memory.RebuildPerson(key);
                const int status = result.contains("error") ? 400 : 200;
                if (result.contains("person")) result["person"].erase("embedding");
                return Reply(std::move(result), status);
            }
            if (!memory.Delete(route.substr(7), key))
                return Reply({{"error", "找不到记录或删除失败"}}, 404);
            return Reply({{"ok", true}});
        }

        if (route == "stats")
        {
            std::map<std::string, std::size_t> counts;
            std::map<std::string, std::size_t> vectors;
            for (const auto& row : memory.Snapshot())
            {
                const auto type = Text(row, "type");
                ++counts[type];
            }
            for (const std::string type : {"event", "video"})
                if (const auto count = memory.IndexedCount(type)) vectors[type] = count;
            return Reply({{"counts", counts}, {"vectors", vectors}});
        }

        const auto query = Trim(request.GetQueryValue("q"));
        if (route == "recall")
            return Reply({{"text", memory.Recall(query, Trim(request.GetQueryValue("group")))}});
        if (route == "graph")
        {
            Rows nodes, edges;
            for (auto row : memory.Snapshot())
            {
                if (Text(row, "type") == "person")
                {
                    row.erase("embedding");
                    nodes.push_back(std::move(row));
                }
                else if (Text(row, "type") == "relation") edges.push_back(std::move(row));
            }
            return Reply({{"nodes", nodes}, {"edges", edges}});
        }

        const auto number = [&](const char* key, std::size_t fallback) {
            try { return static_cast<std::size_t>(std::stoull(request.GetQueryValue(key))); }
            catch (const std::exception&) { return fallback; }
        };
        const auto type = route == "persons" ? "person" : route == "videos" ? "video" : "event";
        return Reply(Catalog(memory, type, query, number("offset", 0),
                             std::clamp<std::size_t>(number("limit", 25), 1, 100)));
    }

    const auto MANIFEST = [] {
        sesame::PluginManifest manifest;
        manifest.name = "memory";
        manifest.version = "0.4.0";
        manifest.author = "sesamebot";
        manifest.description = "群聊事件、人物关系与视频长期记忆";
        return manifest;
    }();

    class MemoryPlugin final : public sesame::IPlugin
    {
    public:
        const sesame::PluginManifest& GetManifest() const override { return MANIFEST; }

        void OnLoad(sesame::IBotContext& context) override
        {
            m_memory = std::make_unique<Memory>(context);
            for (auto& tool : m_tools)
            {
                tool.Bind(*m_memory);
                context.RegisterTool(&tool);
            }
            context.RegisterTurnObserver([this](const sesame::InboundEvent& event, bool continuation,
                                                const std::string& reply) {
                m_memory->Observe(event, continuation, reply);
            });
            context.RegisterUserHint("memory.speaker", [this](const ToolContext& turn) {
                return m_memory->Hint(turn);
            });
            context.RegisterPromptHint("有长期记忆，可用 memory_recall 查事件、memory_person 查人物、"
                "memory_relations 查关系、memory_video 回忆看过的视频，或用 remember_video 记录刚看完的视频。");
            for (const std::string route : {"stats", "events", "persons", "graph", "videos", "recall",
                "reindex", "rebuild_person", "delete_person", "delete_event", "delete_video"})
            {
                context.RegisterWebRoute(route, [this, route](const sesame::HttpRequest& request) {
                    return Manage(*m_memory, route, request);
                });
            }
            m_memory->Start();
        }

        void OnUnload() override { m_memory.reset(); }

    private:
        std::unique_ptr<Memory> m_memory;
        MemoryTool m_tools[6] = {
            {"memory_recall", "回忆群聊里过去发生的事。scope=here 限定当前群。",
            R"({"type":"object","properties":{"query":{"type":"string"},"scope":{"type":"string","enum":["all","here"]}},"required":["query"]})",
            [](Memory& memory, const ToolContext& turn, const Json& args) {
                std::string group;
                if (Lower(Trim(Text(args, "scope"))) == "here" && turn.GetTarget().IsValid() &&
                    turn.GetTarget().GetKind() == sesame::TargetKind::Group)
                    group = std::to_string(turn.GetTarget().GetNumber());
                if (Lower(Trim(Text(args, "scope"))) == "here" && group.empty())
                    return ToolResult::Failure("当前会话没有群号。");
                return ToolResult::Success(memory.Recall(Trim(Text(args, "query")), group));
            }},
            {"memory_person", "按名字或 QQ 查人物卡与跟机器人的关系。",
            R"({"type":"object","properties":{"person":{"type":"string"}},"required":["person"]})",
            [](Memory& memory, const ToolContext& turn, const Json& args) {
                return ToolResult::Success(PersonCard(memory, Trim(Text(args, "person")),
                                                       memory.BotQq(turn.GetSelfNumber())));
            }},
            {"memory_relations", "查一个人的直接关系或两跳联系人。target 留空查自己的关系。",
            R"({"type":"object","properties":{"target":{"type":"string"},"hops":{"type":"integer","minimum":1,"maximum":2}}})",
            [](Memory& memory, const ToolContext& turn, const Json& args) {
                const int hops = Value(args, "hops", 1) == 2 || Trim(Text(args, "hops")) == "2" ? 2 : 1;
                return ToolResult::Success(Relations(memory, Trim(Text(args, "target")),
                                                       memory.BotQq(turn.GetSelfNumber()), hops));
            }},
            {"memory_video", "按以前看过的视频内容检索。",
            R"({"type":"object","properties":{"query":{"type":"string"}},"required":["query"]})",
            [](Memory& memory, const ToolContext&, const Json& args) {
                return ToolResult::Success(FindVideo(memory, Trim(Text(args, "query"))));
            }},
            {"remember_video", "看完视频后记一次。用 40~150 字写自己看到的内容和感受，别抄标题、简介或罗列时间线。",
            R"({"type":"object","properties":{"link":{"type":"string","description":"视频链接或 BV 号"},"title":{"type":"string"},"summary":{"type":"string"}},"required":["link","summary"]})",
            [](Memory& memory, const ToolContext&, const Json& args) {
                const auto link = Trim(Text(args, "link"));
                const auto title = Trim(Text(args, "title"));
                const auto summary = Trim(Text(args, "summary"));
                if (link.empty()) return ToolResult::Failure("需要视频链接。");
                if (summary.empty()) return ToolResult::Failure("需要一句内容摘要。");
                if (Cut(summary, 300) != summary)
                    return ToolResult::Failure("太长了。用你自己的话压缩到 40~150 字，别抄简介。");
                if (!title.empty() && summary.rfind(Cut(title, 12), 0) == 0)
                    return ToolResult::Failure("别用标题开头。写你自己看完记住的东西。");
                for (const std::string marker : {"本视频", "UP主", "简介", "BGM", "未经作者", "素材来自网络", "求三连"})
                {
                    if (summary.find(marker) != std::string::npos)
                        return ToolResult::Failure("这句话像视频简介（出现“" + marker + "”），写你自己的印象。");
                }
                const auto id = memory.Watch(link, title, summary);
                return id ? ToolResult::Success(Json({{"ok", true}, {"id", id}}).dump())
                          : ToolResult::Failure("记录视频时出错了。");
            }},
            {"memory_recent_videos", "返回最近看过的视频链接，供推荐排除重复。days 默认 30。",
            R"({"type":"object","properties":{"days":{"type":"integer","default":30}}})",
            [](Memory& memory, const ToolContext&, const Json& args) {
                return RecentVideos(memory, Value(args, "days", 30));
            }},
        };
    };
}

SESAME_PLUGIN_EXPORT int SesamePluginApiVersion() { return sesame::PLUGIN_API_VERSION; }
SESAME_PLUGIN_EXPORT const sesame::PluginManifest* SesamePluginManifest() { return &MANIFEST; }
SESAME_PLUGIN_EXPORT sesame::IPlugin* SesamePluginCreate(sesame::IBotContext*) { return new MemoryPlugin; }
SESAME_PLUGIN_EXPORT void SesamePluginDestroy(sesame::IPlugin* plugin) { delete plugin; }
