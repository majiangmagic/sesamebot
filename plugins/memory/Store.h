#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include <windows.h>
#include <nlohmann/json.hpp>

namespace memory
{
    using Json = nlohmann::json;
    namespace fs = std::filesystem;

    inline std::string Text(const Json& row, const char* key)
    {
        const auto value = row.find(key);
        return value != row.end() && value->is_string() ? value->get<std::string>() : "";
    }

    template<typename T>
    T Value(const Json& row, const char* key, T fallback)
    {
        try { return row.value(key, fallback); }
        catch (const Json::exception&) { return fallback; }
    }

    inline std::string Trim(const std::string& text)
    {
        const auto begin = text.find_first_not_of(" \t\r\n");
        return begin == std::string::npos ? "" :
            text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1);
    }

    inline Json ReadJson(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        return input ? Json::parse(input, nullptr, false) : Json();
    }

    using Rows = std::vector<Json>;

    class Store
    {
    public:
        explicit Store(fs::path root) : m_root(std::move(root))
        {
            fs::create_directories(m_root);
            const auto current = m_root / "memory-v2.json";
            if (fs::exists(current))
            {
                auto snapshot = ReadJson(current);
                if (!snapshot.is_array())
                    throw std::runtime_error("memory-v2.json 损坏，无法加载记忆库");
                m_rows = snapshot.get<Rows>();
            }
            else
            {
                ImportJsonl();
            }

            for (auto& row : m_rows)
            {
                if (Text(row, "type") == "event" || Text(row, "type") == "video" ||
                    Text(row, "type") == "pending")
                {
                    const auto id = Value(row, "id", 0LL);
                    if (id > 0) m_nextId = std::max(m_nextId, id + 1);
                }
            }
            for (auto& row : m_rows)
            {
                if (Text(row, "type") == "event" || Text(row, "type") == "video" ||
                    Text(row, "type") == "pending")
                {
                    if (Value(row, "id", 0LL) <= 0) row["id"] = m_nextId++;
                }
            }
            ReplayJournal();
        }

        const fs::path& Root() const { return m_root; }

        Rows Snapshot() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_rows;
        }

        Rows OfType(const std::string& type) const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            Rows rows;
            for (const auto& row : m_rows)
            {
                if (Text(row, "type") == type) rows.push_back(row);
            }
            return rows;
        }

        // Pending rows are journaled on arrival so a restart can resume the conversation.
        bool Capture(Json row)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto message = Text(row, "message");
            const auto group = Text(row, "group");
            if (!message.empty() && std::any_of(m_rows.begin(), m_rows.end(), [&](const auto& item) {
                    return Text(item, "type") == "pending" && Text(item, "group") == group &&
                           Text(item, "message") == message;
                }))
            {
                return false;
            }
            row["id"] = m_nextId++;
            std::ofstream output(m_root / "pending.jsonl", std::ios::app | std::ios::binary);
            output << '\n' << row.dump() << '\n';
            output.close();
            if (!output) throw std::runtime_error("写入待总结消息失败");
            m_rows.push_back(std::move(row));
            return true;
        }

        template<typename Update>
        bool Commit(Update update)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto rows = m_rows;
            if (!update(rows, m_nextId)) return false;
            auto snapshot = Json(rows);
            snapshot.push_back({{"type", "watermark"}, {"id", m_nextId - 1}});
            if (!Save(m_root / "memory-v2.json", snapshot)) return false;
            m_rows.swap(rows);
            // The committed snapshot carries the journal watermark. An interrupted
            // truncation is safe because reopening only replays newer ids.
            std::ofstream reset(m_root / "pending.jsonl", std::ios::binary | std::ios::trunc);
            return true;
        }

        static bool Save(const fs::path& file, const Json& data)
        {
            const auto temporary = fs::path(file).concat(L".tmp");
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            output << data.dump();
            output.close();
            if (output && MoveFileExW(temporary.c_str(), file.c_str(),
                                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                return true;

            std::error_code error;
            fs::remove(temporary, error);
            return false;
        }

    private:
        void ImportJsonl()
        {
            std::ifstream input(m_root / "memory.jsonl", std::ios::binary);
            for (std::string line; std::getline(input, line);)
            {
                auto row = Json::parse(line, nullptr, false);
                auto kind = Text(row, "type");
                if (kind.empty() && row.is_object() && row.contains("tags") &&
                    row["tags"].is_array() && !row["tags"].empty() && row["tags"][0].is_string())
                {
                    kind = row["tags"][0].get<std::string>();
                    row["type"] = kind;
                    if (kind == "person" && Text(row, "qq").empty())
                    {
                        const auto legacy = Text(row, "text");
                        const auto close = legacy.find(")：");
                        const auto open = legacy.find('(');
                        if (open != std::string::npos && close != std::string::npos && open < close)
                        {
                            row["name"] = legacy.substr(0, open);
                            row["qq"] = legacy.substr(open + 1, close - open - 1);
                            row["profile"] = legacy.substr(close + std::string(")：").size());
                        }
                    }
                }
                if (kind == "event" || kind == "person" || kind == "relation" || kind == "video")
                    m_rows.push_back(std::move(row));
            }
        }

        void ReplayJournal()
        {
            long long watermark = 0;
            // A snapshot always includes its own watermark even when it consumed every pending row.
            m_rows.erase(std::remove_if(m_rows.begin(), m_rows.end(), [&](const auto& row) {
                if (Text(row, "type") != "watermark") return false;
                watermark = std::max(watermark, Value(row, "id", 0LL));
                return true;
            }), m_rows.end());
            m_nextId = std::max(m_nextId, watermark + 1);

            std::ifstream input(m_root / "pending.jsonl", std::ios::binary);
            for (std::string line; std::getline(input, line);)
            {
                auto row = Json::parse(line, nullptr, false);
                const auto id = Value(row, "id", 0LL);
                if (Text(row, "type") == "pending" && id > watermark)
                {
                    m_rows.push_back(std::move(row));
                    m_nextId = std::max(m_nextId, id + 1);
                }
            }
        }

        fs::path m_root;
        mutable std::mutex m_mutex;
        Rows m_rows;
        long long m_nextId = 1;
    };
}
