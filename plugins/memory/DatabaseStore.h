#pragma once

#include "Store.h"
#include "sesame/plugin/IBotContext.h"

#include <iterator>
#include <mutex>
#include <string_view>
#include <set>

namespace memory
{
    // Maps memory records onto relational tables and keeps the existing batch updates atomic.
    class DatabaseStore
    {
    public:
        DatabaseStore(sesame::IBotContext& context, fs::path root)
            : m_root(std::move(root)), m_db(context.OpenDatabase(m_root / "memory.db"))
        {
            m_db->Write([&](auto& tx) {
                const bool combinedSchema = !tx.Query(
                    "SELECT 1 FROM pragma_table_info('events') WHERE name='record_key'").empty();
                if (combinedSchema)
                {
                    for (const auto& table : Tables())
                    {
                        if (std::string_view(table.name) == "relation_progress") continue;
                        tx.Execute("ALTER TABLE " + std::string(table.name) + " RENAME TO previous_" + table.name);
                    }
                }
                for (const auto& table : Tables()) tx.Execute(table.schema);
                tx.Execute("CREATE TABLE IF NOT EXISTS event_groups(event_id INTEGER PRIMARY KEY "
                           "REFERENCES events(id) ON DELETE CASCADE, group_id TEXT NOT NULL)");
                tx.Execute("CREATE TABLE IF NOT EXISTS edge_changes(a TEXT, b TEXT, kind TEXT, date TEXT NOT NULL,"
                           "PRIMARY KEY(a,b,kind), FOREIGN KEY(a,b,kind) REFERENCES person_edges(a,b,kind) "
                           "ON DELETE CASCADE)");
                if (combinedSchema) CopyBusinessTables(tx);
                tx.Execute("CREATE INDEX IF NOT EXISTS pending_message ON pending(group_id, message_id)");
                tx.Execute("CREATE TABLE IF NOT EXISTS memory_meta(key TEXT PRIMARY KEY, value INTEGER NOT NULL)");
                if (tx.Query("SELECT value FROM memory_meta WHERE key='next_id'").empty())
                {
                    LegacyStore legacy(m_root);
                    ByKey(legacy.Snapshot());
                    for (const auto& row : legacy.Snapshot()) SaveRow(tx, row);
                    tx.Execute("INSERT INTO memory_meta VALUES('next_id', ?)",
                               {static_cast<std::int64_t>(legacy.NextId())});
                }
                return true;
            });
            m_db->PrepareVectorFiles({"events", "videos"});
            RemoveOrphanedVectors();
        }

        const fs::path& Root() const { return m_root; }

        Rows Snapshot() const
        {
            std::lock_guard guard(m_mutex);
            return ReadAll(*m_db);
        }

        Rows OfType(const std::string& type) const
        {
            return ReadTable(*m_db, FindTable(type));
        }

        bool Capture(Json row)
        {
            std::lock_guard guard(m_mutex);
            return m_db->Write([&](auto& tx) {
                const auto message = Text(row, "message");
                if (!message.empty() && !tx.Query(
                    "SELECT 1 FROM pending WHERE group_id=? AND message_id=? LIMIT 1",
                    {Text(row, "group"), message}).empty()) return false;
                const auto next = NextId(tx);
                row["id"] = next;
                SaveRow(tx, row);
                SetNextId(tx, next + 1);
                return true;
            });
        }

        template<typename Update>
        bool Commit(Update update)
        {
            std::lock_guard guard(m_mutex);
            return m_db->Write([&](auto& tx) {
                const auto previous = ReadAll(tx);
                auto rows = previous;
                auto next = NextId(tx);
                if (!update(rows, next)) return false;
                const auto old = ByKey(previous);
                const auto current = ByKey(rows);
                for (const auto& [key, row] : old)
                    if (!current.count(key)) DeleteRow(tx, *row);
                // Preserve insertion order for batches that read the oldest rows first.
                for (const auto& row : rows)
                {
                    const auto existing = old.find(Key(row));
                    if (existing == old.end() || *existing->second != row) SaveRow(tx, row);
                }
                SetNextId(tx, next);
                return true;
            });
        }

        Rows Search(const std::string& type, const std::vector<float>& embedding,
                    std::size_t limit, const std::string& group) const
        {
            if (embedding.empty() || limit == 0) return {};
            std::lock_guard guard(m_mutex);
            const auto& table = FindTable(type);
            std::vector<std::int64_t> allowed;
            if (!group.empty())
            {
                for (const auto& row : ReadTable(*m_db, table))
                {
                    const auto source = Text(row, "group");
                    if (source == group || (source.empty() && ContainsNumber(Text(row, "text"), group)))
                        allowed.push_back(Value(row, "id", std::int64_t{0}));
                }
            }

            Rows rows;
            for (const auto& hit : m_db->SearchVectors(table.name, embedding, limit,
                                                      group.empty() ? nullptr : &allowed))
            {
                auto match = ReadTable(*m_db, table, " WHERE id=?", {hit.id});
                if (match.empty()) continue;
                match.front()["score"] = hit.score;
                rows.push_back(std::move(match.front()));
            }
            return rows;
        }

        std::set<std::int64_t> Indexed(const std::string& type) const
        {
            const auto ids = m_db->VectorIds(FindTable(type).name);
            return {ids.begin(), ids.end()};
        }

        void Backup(const fs::path& directory) const
        {
            std::lock_guard guard(m_mutex);
            fs::create_directories(directory);
            m_db->Backup(directory / "memory.db");
            m_db->BackupVectorFiles(directory, {"events", "videos"});
        }

    private:
        enum class Kind { Text, Integer, Real, Boolean, Json };
        struct Field { const char* key; const char* column; Kind kind; };
        struct Table
        {
            const char* type;
            const char* name;
            const char* primaryKey;
            const char* schema;
            std::vector<const char*> keys;
            std::vector<Field> fields;
        };

        static const std::vector<Table>& Tables()
        {
            using K = Kind;
            static const std::vector<Table> tables = {
                {"pending", "pending", "rowid",
                    "CREATE TABLE IF NOT EXISTS pending(message_id TEXT, group_id TEXT NOT NULL, time REAL,"
                    "qq TEXT, text TEXT, is_bot INTEGER NOT NULL)", {"id"},
                    {{"id", "rowid", K::Integer}, {"message", "message_id", K::Text},
                     {"group", "group_id", K::Text}, {"time", "time", K::Real}, {"qq", "qq", K::Text},
                     {"text", "text", K::Text}, {"bot", "is_bot", K::Boolean}}},
                {"event", "events", "id", "CREATE TABLE IF NOT EXISTS events(id INTEGER PRIMARY KEY,"
                    "summary TEXT NOT NULL, importance REAL NOT NULL, time REAL NOT NULL)", {"id"},
                    {{"id", "id", K::Integer}, {"text", "summary", K::Text},
                     {"importance", "importance", K::Real}, {"created_at", "time", K::Real}}},
                {"person", "persons", "qq", "CREATE TABLE IF NOT EXISTS persons(qq TEXT PRIMARY KEY NOT NULL,"
                    "name TEXT, profile TEXT)", {"qq"},
                    {{"qq", "qq", K::Text}, {"name", "name", K::Text}, {"profile", "profile", K::Text}}},
                {"relation", "person_edges", "a,b,kind", "CREATE TABLE IF NOT EXISTS person_edges(a TEXT NOT NULL,"
                    "b TEXT NOT NULL, kind TEXT NOT NULL, weight REAL NOT NULL, PRIMARY KEY(a,b,kind))",
                    {"a", "b", "kind"},
                    {{"a", "a", K::Text}, {"b", "b", K::Text}, {"kind", "kind", K::Text},
                     {"weight", "weight", K::Real}}},
                {"video", "videos", "id", "CREATE TABLE IF NOT EXISTS videos(id INTEGER PRIMARY KEY,"
                    "link TEXT NOT NULL, title TEXT, summary TEXT, watched_at REAL, importance REAL)", {"id"},
                    {{"id", "id", K::Integer}, {"link", "link", K::Text}, {"title", "title", K::Text},
                     {"summary", "summary", K::Text}, {"watched_at", "watched_at", K::Real},
                     {"importance", "importance", K::Real}}},
                {"person_pending", "person_pending", "event_id",
                    "CREATE TABLE IF NOT EXISTS person_pending(event_id INTEGER PRIMARY KEY, group_id TEXT,"
                    "summary TEXT, participants TEXT)", {"event_id"},
                    {{"event_id", "event_id", K::Integer}, {"group", "group_id", K::Text},
                     {"text", "summary", K::Text}, {"participants", "participants", K::Json}}},
                {"daily_maintenance", "daily_maintenance", "singleton",
                    "CREATE TABLE IF NOT EXISTS daily_maintenance(singleton INTEGER PRIMARY KEY, date TEXT)", {},
                    {{"date", "date", K::Text}, {"singleton", "singleton", K::Integer}}},
                {"relation_progress", "relation_progress", "group_id",
                    "CREATE TABLE IF NOT EXISTS relation_progress(group_id TEXT PRIMARY KEY NOT NULL,"
                    "pending INTEGER NOT NULL)", {"group"},
                    {{"group", "group_id", K::Text}, {"pending", "pending", K::Integer}}}
            };
            return tables;
        }

        static const Table& FindTable(const std::string& type)
        {
            for (const auto& table : Tables())
                if (type == table.type) return table;
            throw std::invalid_argument("unknown memory record type: " + type);
        }

        static void CopyBusinessTables(sesame::IDatabaseTransaction& tx)
        {
            tx.Execute("INSERT INTO pending(rowid,message_id,group_id,time,qq,text,is_bot) "
                       "SELECT id,message_id,group_id,time,qq,text,is_bot FROM previous_pending");
            tx.Execute("INSERT INTO events SELECT id,summary,importance,time FROM previous_events");
            tx.Execute("INSERT INTO persons SELECT qq,name,profile FROM previous_persons");
            tx.Execute("INSERT INTO person_edges SELECT a,b,kind,weight FROM previous_person_edges");
            tx.Execute("INSERT INTO videos SELECT id,link,title,summary,watched_at,importance FROM previous_videos");
            tx.Execute("INSERT INTO person_pending SELECT event_id,group_id,summary,participants "
                       "FROM previous_person_pending");
            tx.Execute("INSERT INTO daily_maintenance SELECT singleton,date FROM previous_daily_maintenance");
            tx.Execute("INSERT INTO event_groups SELECT id,group_id FROM previous_events WHERE group_id<>''");
            tx.Execute("INSERT INTO edge_changes SELECT a,b,kind,last_changed_on FROM previous_person_edges "
                       "WHERE last_changed_on<>''");
            for (const auto& table : Tables())
                if (std::string_view(table.name) != "relation_progress")
                    tx.Execute("DROP TABLE previous_" + std::string(table.name));
        }

        void RemoveOrphanedVectors()
        {
            for (const std::string type : {"event", "video"})
            {
                const auto* table = FindTable(type).name;
                auto orphaned = Indexed(type);
                for (const auto& row : OfType(type))
                    orphaned.erase(Value(row, "id", std::int64_t{0}));
                if (orphaned.empty()) continue;
                m_db->Write([&](auto& tx) {
                    for (const auto id : orphaned) tx.DeleteVector(table, id);
                    return true;
                });
            }
        }

        static sesame::DatabaseValue ToSql(const Json& value, Kind kind)
        {
            if (value.is_null()) return nullptr;
            switch (kind)
            {
            case Kind::Text:
                return value.is_string() ? value.get<std::string>() : value.dump();
            case Kind::Integer:
                return value.get<std::int64_t>();
            case Kind::Real:
                return value.get<double>();
            case Kind::Boolean:
                return static_cast<std::int64_t>(value.is_boolean() ? value.get<bool>() : value.get<int>() != 0);
            case Kind::Json: return value.dump();
            }
            throw std::logic_error("unknown memory column type");
        }

        static Json FromSql(const sesame::DatabaseValue& value, Kind kind)
        {
            if (std::holds_alternative<std::nullptr_t>(value)) return nullptr;
            if (kind == Kind::Boolean) return std::get<std::int64_t>(value) != 0;
            if (kind == Kind::Json) return Json::parse(std::get<std::string>(value));
            if (const auto* integer = std::get_if<std::int64_t>(&value)) return *integer;
            if (const auto* real = std::get_if<double>(&value)) return *real;
            return std::get<std::string>(value);
        }

        template<typename Db>
        static Rows ReadTable(Db& db, const Table& table, const std::string& filter = {},
                              const sesame::DatabaseParameters& parameters = {})
        {
            Rows rows;
            const std::string_view type = table.type;
            std::string columns = "rowid, *";
            if (type == "event")
                columns += ", (SELECT group_id FROM event_groups WHERE event_id=events.id) AS source_group";
            if (type == "relation")
                columns += ", (SELECT date FROM edge_changes WHERE a=person_edges.a AND b=person_edges.b "
                           "AND kind=person_edges.kind) AS last_changed";
            for (const auto& values : db.Query("SELECT " + columns + " FROM " + table.name +
                 filter + " ORDER BY rowid", parameters))
            {
                Json row{{"type", table.type}};
                if (type == "event")
                    if (const auto* group = std::get_if<std::string>(&values.at("source_group"))) row["group"] = *group;
                if (type == "relation")
                    if (const auto* date = std::get_if<std::string>(&values.at("last_changed")))
                        row["last_changed_on"] = *date;
                for (const auto& field : table.fields)
                {
                    if (std::string_view(field.key) == "singleton") continue;
                    auto value = FromSql(values.at(field.column), field.kind);
                    if (!value.is_null()) row[field.key] = std::move(value);
                }
                rows.push_back(std::move(row));
            }
            return rows;
        }

        template<typename Db>
        static Rows ReadAll(Db& db)
        {
            Rows rows;
            for (const auto& table : Tables())
            {
                auto batch = ReadTable(db, table);
                rows.insert(rows.end(), std::make_move_iterator(batch.begin()), std::make_move_iterator(batch.end()));
            }
            return rows;
        }

        static std::string Key(const Json& row)
        {
            const auto& table = FindTable(Text(row, "type"));
            auto fields = Json::array({table.type});
            for (const auto* key : table.keys) fields.push_back(row.at(key));
            return fields.dump();
        }

        static std::map<std::string, const Json*> ByKey(const Rows& rows)
        {
            std::map<std::string, const Json*> result;
            for (const auto& row : rows)
                if (!result.emplace(Key(row), &row).second)
                    throw std::runtime_error("duplicate memory record");
            return result;
        }

        static std::int64_t VectorId(const Json& row)
        {
            const auto type = Text(row, "type");
            return (type == "event" || type == "video") ? Value(row, "id", std::int64_t{0}) : 0;
        }

        static void SaveRow(sesame::IDatabaseTransaction& tx, const Json& row)
        {
            const auto& table = FindTable(Text(row, "type"));
            const auto type = Text(row, "type");
            std::string columns, placeholders, assignments;
            sesame::DatabaseParameters values;
            for (const auto& field : table.fields)
            {
                const auto column = std::string(field.column);
                if (!columns.empty())
                {
                    columns += ", ";
                    placeholders += ", ";
                    assignments += ", ";
                }
                columns += column;
                placeholders += "?";
                assignments += column + "=excluded." + column;
                if (column == "singleton") values.emplace_back(std::int64_t{1});
                else if (column == "is_bot") values.push_back(ToSql(row.value(field.key, Json(false)), field.kind));
                else values.push_back(ToSql(row.value(field.key, Json()), field.kind));
            }
            tx.Execute("INSERT INTO " + std::string(table.name) + "(" + columns + ") VALUES(" +
                       placeholders + ") ON CONFLICT(" + table.primaryKey + ") DO UPDATE SET " +
                       assignments, values);

            const auto vectorId = VectorId(row);
            const auto group = Text(row, "group");
            if (type == "event" && !group.empty())
                tx.Execute("INSERT INTO event_groups VALUES(?,?) ON CONFLICT(event_id) "
                           "DO UPDATE SET group_id=excluded.group_id", {vectorId, group});

            const auto changed = Text(row, "last_changed_on");
            if (type == "relation" && !changed.empty())
                tx.Execute("INSERT INTO edge_changes VALUES(?,?,?,?) ON CONFLICT(a,b,kind) "
                           "DO UPDATE SET date=excluded.date",
                           {Text(row, "a"), Text(row, "b"), Text(row, "kind"), changed});

            if (vectorId <= 0 || !row.contains("embedding")) return;
            const auto embedding = Value(row, "embedding", std::vector<float>{});
            if (embedding.empty()) tx.DeleteVector(table.name, vectorId);
            else tx.UpsertVector(table.name, vectorId, embedding);
        }

        static void DeleteRow(sesame::IDatabaseTransaction& tx, const Json& row)
        {
            const auto& table = FindTable(Text(row, "type"));
            std::string where;
            sesame::DatabaseParameters parameters;
            if (table.keys.empty()) where = "singleton=1";
            for (const auto* key : table.keys)
            {
                const auto field = std::find_if(table.fields.begin(), table.fields.end(),
                    [&](const auto& item) { return std::string_view(item.key) == key; });
                if (!where.empty()) where += " AND ";
                where += std::string(field->column) + "=?";
                parameters.push_back(ToSql(row.at(key), field->kind));
            }
            tx.Execute("DELETE FROM " + std::string(table.name) + " WHERE " + where, parameters);
            const auto id = VectorId(row);
            if (id > 0) tx.DeleteVector(table.name, id);
        }

        static long long NextId(sesame::IDatabaseTransaction& tx)
        {
            return std::get<std::int64_t>(tx.Query("SELECT value FROM memory_meta WHERE key='next_id'")
                                             .front().at("value"));
        }

        static void SetNextId(sesame::IDatabaseTransaction& tx, long long next)
        {
            tx.Execute("UPDATE memory_meta SET value=? WHERE key='next_id'", {static_cast<std::int64_t>(next)});
        }

        fs::path m_root;
        std::shared_ptr<sesame::IDatabase> m_db;
        mutable std::mutex m_mutex;
    };
}
