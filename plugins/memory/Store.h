#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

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

    inline bool ContainsNumber(const std::string& text, const std::string& number)
    {
        if (number.empty()) return false;
        for (auto pos = text.find(number); pos != std::string::npos; pos = text.find(number, pos + 1))
        {
            const auto end = pos + number.size();
            if ((pos == 0 || !std::isdigit(static_cast<unsigned char>(text[pos - 1]))) &&
                (end == text.size() || !std::isdigit(static_cast<unsigned char>(text[end]))))
                return true;
        }
        return false;
    }

    inline Json ReadJson(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        return input ? Json::parse(input, nullptr, false) : Json();
    }

    using Rows = std::vector<Json>;

    class LegacyStore
    {
    public:
        explicit LegacyStore(fs::path root) : m_root(std::move(root))
        {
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

            std::unordered_map<long long, std::string> eventGroups;
            for (const auto& row : m_rows)
            {
                const auto type = Text(row, "type");
                if (type == "event" || type == "video" || type == "pending")
                {
                    const auto id = Value(row, "id", 0LL);
                    if (id > 0) m_nextId = std::max(m_nextId, id + 1);
                    if (type == "event" && id > 0) eventGroups.emplace(id, Text(row, "group"));
                }
            }
            for (auto& row : m_rows)
            {
                const auto type = Text(row, "type");
                if (type == "event" || type == "video" || type == "pending")
                {
                    if (Value(row, "id", 0LL) <= 0) row["id"] = m_nextId++;
                }
                if (type == "person_pending" && Text(row, "group").empty())
                {
                    const auto event = eventGroups.find(Value(row, "event_id", 0LL));
                    if (event != eventGroups.end()) row["group"] = event->second;
                }
            }
            ReplayJournal();
        }

        const Rows& Snapshot() const { return m_rows; }
        long long NextId() const { return m_nextId; }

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
        Rows m_rows;
        long long m_nextId = 1;
    };
}
