#include "sesame/storage/IDatabase.h"

#include <faiss/IndexFlat.h>
#include <faiss/IndexIDMap.h>
#include <faiss/impl/IDSelector.h>
#include <faiss/index_io.h>
#include <io.h>
#include <windows.h>
#include <sqlite3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <type_traits>

namespace sesame
{
    namespace
    {
        [[noreturn]] void Fail(sqlite3* db, const char* operation)
        {
            throw std::runtime_error(std::string(operation) + ": " + sqlite3_errmsg(db));
        }

        using Connection = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
        using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

        Connection Open(const std::filesystem::path& path)
        {
            sqlite3* raw = nullptr;
            const int status = sqlite3_open_v2(path.u8string().c_str(), &raw,
                SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
            Connection db(raw, sqlite3_close);
            if (status != SQLITE_OK)
            {
                if (raw) Fail(raw, "open database");
                throw std::runtime_error("open database failed");
            }
            sqlite3_busy_timeout(raw, 5000);
            return db;
        }

        Statement Prepare(sqlite3* db, const std::string& sql, const DatabaseParameters& values)
        {
            sqlite3_stmt* raw = nullptr;
            const char* tail = nullptr;
            if (sqlite3_prepare_v2(db, sql.c_str(), -1, &raw, &tail) != SQLITE_OK)
                Fail(db, "prepare SQL");
            Statement stmt(raw, sqlite3_finalize);
            if (!raw || sql.find('\0') != std::string::npos ||
                std::string(tail).find_first_not_of(" \t\r\n") != std::string::npos)
                throw std::invalid_argument("expected one SQL statement");
            if (static_cast<std::size_t>(sqlite3_bind_parameter_count(raw)) != values.size())
                throw std::invalid_argument("wrong number of SQL parameters");
            for (std::size_t i = 0; i < values.size(); ++i)
            {
                const auto position = static_cast<int>(i + 1);
                const int result = std::visit([&](const auto& value) {
                    using T = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<T, std::nullptr_t>)
                        return sqlite3_bind_null(raw, position);
                    else if constexpr (std::is_same_v<T, std::int64_t>)
                        return sqlite3_bind_int64(raw, position, value);
                    else if constexpr (std::is_same_v<T, double>)
                        return sqlite3_bind_double(raw, position, value);
                    else if constexpr (std::is_same_v<T, std::string>)
                        return sqlite3_bind_text64(raw, position, value.data(), value.size(),
                                                  SQLITE_TRANSIENT, SQLITE_UTF8);
                    else if (value.empty())
                        return sqlite3_bind_zeroblob(raw, position, 0);
                    else
                        return sqlite3_bind_blob64(raw, position, value.data(), value.size(), SQLITE_TRANSIENT);
                }, values[i]);
                if (result != SQLITE_OK) Fail(db, "bind SQL parameter");
            }
            return stmt;
        }

        DatabaseValue Column(sqlite3_stmt* stmt, int column)
        {
            switch (sqlite3_column_type(stmt, column))
            {
            case SQLITE_INTEGER: return static_cast<std::int64_t>(sqlite3_column_int64(stmt, column));
            case SQLITE_FLOAT: return sqlite3_column_double(stmt, column);
            case SQLITE_TEXT:
            {
                const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt, column));
                return std::string(text, sqlite3_column_bytes(stmt, column));
            }
            case SQLITE_BLOB:
            {
                const auto* bytes = static_cast<const std::uint8_t*>(sqlite3_column_blob(stmt, column));
                const auto size = sqlite3_column_bytes(stmt, column);
                return size == 0 ? DatabaseBlob{} : DatabaseBlob(bytes, bytes + size);
            }
            default: return nullptr;
            }
        }

        DatabaseRows Read(sqlite3* db, const std::string& sql, const DatabaseParameters& values = {})
        {
            auto stmt = Prepare(db, sql, values);
            if (!sqlite3_stmt_readonly(stmt.get())) throw std::invalid_argument("Query requires read-only SQL");
            DatabaseRows rows;
            int result;
            while ((result = sqlite3_step(stmt.get())) == SQLITE_ROW)
            {
                auto& row = rows.emplace_back();
                for (int column = 0; column < sqlite3_column_count(stmt.get()); ++column)
                    row.emplace(sqlite3_column_name(stmt.get(), column), Column(stmt.get(), column));
            }
            if (result != SQLITE_DONE) Fail(db, "query SQL");
            return rows;
        }

        void Run(sqlite3* db, const std::string& sql, const DatabaseParameters& values = {})
        {
            auto stmt = Prepare(db, sql, values);
            int result;
            do { result = sqlite3_step(stmt.get()); } while (result == SQLITE_ROW);
            if (result != SQLITE_DONE) Fail(db, "execute SQL");
        }

        // Keep transaction control and index recovery inside the storage API.
        int Authorize(void*, int action, const char* first, const char* second, const char*, const char*)
        {
            switch (action)
            {
            case SQLITE_TRANSACTION: case SQLITE_SAVEPOINT: case SQLITE_ATTACH: case SQLITE_DETACH:
                return SQLITE_DENY;
            case SQLITE_PRAGMA:
                if (first && sqlite3_stricmp(first, "writable_schema") == 0) return SQLITE_DENY;
                break;
            default:
                break;
            }
            for (const char* name : {first, second})
                if (name && (sqlite3_stricmp(name, "_sesame_vectors") == 0 ||
                             sqlite3_stricmp(name, "_sesame_index_commits") == 0))
                    return SQLITE_DENY;
            return SQLITE_OK;
        }

        class SqlScope
        {
        public:
            explicit SqlScope(sqlite3* db) : m_db(db) { sqlite3_set_authorizer(m_db, Authorize, nullptr); }
            ~SqlScope() { sqlite3_set_authorizer(m_db, nullptr, nullptr); }
        private:
            sqlite3* m_db;
        };

        std::vector<float> Normalized(const std::vector<float>& embedding)
        {
            double square = 0.0;
            for (const float value : embedding)
            {
                if (!std::isfinite(value)) throw std::invalid_argument("non-finite vector component");
                square += static_cast<double>(value) * value;
            }
            auto normalized = embedding;
            if (square > 0)
            {
                const double norm = std::sqrt(square);
                for (auto& value : normalized) value = static_cast<float>(value / norm);
            }
            return normalized;
        }

        class Transaction final : public IDatabaseTransaction
        {
        public:
            explicit Transaction(sqlite3* db) : m_db(db) {}

            DatabaseRows Query(const std::string& sql, const DatabaseParameters& values) override
            {
                SqlScope guard(m_db);
                return Read(m_db, sql, values);
            }

            void Execute(const std::string& sql, const DatabaseParameters& values) override
            {
                SqlScope guard(m_db);
                Run(m_db, sql, values);
            }

            void UpsertVector(const std::string& collection, std::int64_t id,
                              const std::vector<float>& embedding) override
            {
                if (id <= 0 || embedding.empty())
                    throw std::invalid_argument("vector requires a positive ID and embedding");
                changes[collection][id] = Normalized(embedding);
            }

            void DeleteVector(const std::string& collection, std::int64_t id) override
            {
                changes[collection][id] = {};
            }

            std::map<std::string, std::map<std::int64_t, std::vector<float>>> changes;

        private:
            sqlite3* m_db;
        };

        using Index = std::unique_ptr<faiss::IndexIDMap>;
        using File = std::unique_ptr<FILE, decltype(&fclose)>;

        [[noreturn]] void FileError(const std::filesystem::path& path)
        {
            throw std::runtime_error("FAISS index file operation failed: " + path.u8string());
        }

        File OpenIndexFile(const std::filesystem::path& path, const wchar_t* mode)
        {
            File file(_wfopen(path.c_str(), mode), fclose);
            if (!file) FileError(path);
            return file;
        }

        Index ReadIndex(const std::filesystem::path& path)
        {
            auto file = OpenIndexFile(path, L"rb");
            std::unique_ptr<faiss::Index> stored(faiss::read_index(file.get()));
            auto* index = dynamic_cast<faiss::IndexIDMap*>(stored.get());
            if (!index || !dynamic_cast<faiss::IndexFlat*>(index->index) ||
                index->ntotal != static_cast<faiss::idx_t>(index->id_map.size()) ||
                index->ntotal != index->index->ntotal ||
                (index->metric_type != faiss::METRIC_INNER_PRODUCT &&
                 index->metric_type != faiss::METRIC_L2))
                throw std::runtime_error("unsupported FAISS index format: " + path.u8string());
            stored.release();
            return Index(index);
        }

        Index NewIndex(int dimensions)
        {
            auto flat = std::make_unique<faiss::IndexFlatIP>(dimensions);
            auto index = std::make_unique<faiss::IndexIDMap>(flat.get());
            index->own_fields = true;
            flat.release();
            return index;
        }

        void SaveIndex(const std::filesystem::path& path, const faiss::Index& index)
        {
            auto file = OpenIndexFile(path, L"wb");
            faiss::write_index(&index, file.get());
            if (fflush(file.get()) != 0 || _commit(_fileno(file.get())) != 0) FileError(path);
        }

        class PluginDatabase final : public IDatabase
        {
        public:
            explicit PluginDatabase(const std::filesystem::path& path)
                : m_db(Open(path)), m_directory(path.parent_path())
            {
                Run(m_db.get(), "PRAGMA foreign_keys=ON");
                Run(m_db.get(), "PRAGMA journal_mode=WAL");
                Run(m_db.get(), "PRAGMA synchronous=FULL");
                Run(m_db.get(), "CREATE TABLE IF NOT EXISTS _sesame_index_commits("
                                "collection TEXT PRIMARY KEY) WITHOUT ROWID");
                RecoverCommitted();
            }

            DatabaseRows Query(const std::string& sql, const DatabaseParameters& values) override
            {
                std::lock_guard guard(m_mutex);
                SqlScope sqlScope(m_db.get());
                return Read(m_db.get(), sql, values);
            }

            bool Write(const std::function<bool(IDatabaseTransaction&)>& work) override
            {
                std::lock_guard guard(m_mutex);
                auto* db = m_db.get();
                Transaction transaction(db);
                for (;;)
                {
                    Run(db, "BEGIN IMMEDIATE");
                    try
                    {
                        // Commit recovery before reusing any staging path.
                        if (InstallStaged())
                        {
                            Run(db, "COMMIT");
                            continue;
                        }
                        if (!work(transaction))
                        {
                            Run(db, "ROLLBACK");
                            return false;
                        }
                        Stage(transaction);
                        Run(db, "COMMIT");
                        break;
                    }
                    catch (...)
                    {
                        sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
                        throw;
                    }
                }

                if (!transaction.changes.empty())
                {
                    m_indexes.clear();
                    // SQLite has committed. An interrupted rename is retried before any vector read or write.
                    try { RecoverCommitted(); }
                    catch (const std::exception&) {}
                }
                return true;
            }

            std::vector<VectorHit> SearchVectors(const std::string& collection,
                const std::vector<float>& embedding, std::size_t limit,
                const std::vector<std::int64_t>* allowedIds) override
            {
                if (embedding.empty() || limit == 0 || (allowedIds && allowedIds->empty())) return {};
                const auto query = Normalized(embedding);
                std::lock_guard guard(m_mutex);
                CheckVectorFiles();
                const auto* index = LoadIndex(collection);
                if (!index || index->d != static_cast<int>(embedding.size()) || index->ntotal == 0) return {};

                const auto count = std::min(limit, static_cast<std::size_t>(index->ntotal));
                std::vector<faiss::idx_t> ids(count);
                std::vector<float> scores(count);
                std::unique_ptr<faiss::IDSelectorBatch> selector;
                faiss::SearchParameters parameters;
                if (allowedIds)
                {
                    selector = std::make_unique<faiss::IDSelectorBatch>(allowedIds->size(), allowedIds->data());
                    parameters.sel = selector.get();
                }
                index->search(1, query.data(), count, scores.data(), ids.data(),
                              allowedIds ? &parameters : nullptr);
                std::vector<VectorHit> hits;
                hits.reserve(count);
                for (std::size_t i = 0; i < count; ++i)
                    if (ids[i] >= 0)
                    {
                        const auto score = index->metric_type == faiss::METRIC_L2
                            ? 1.0f - scores[i] / 2.0f : scores[i];
                        hits.push_back({ids[i], std::clamp(score, -1.0f, 1.0f)});
                    }
                return hits;
            }

            std::vector<std::int64_t> VectorIds(const std::string& collection, std::size_t dimensions) override
            {
                std::lock_guard guard(m_mutex);
                CheckVectorFiles();
                const auto* index = LoadIndex(collection);
                if (!index || (dimensions && dimensions != static_cast<std::size_t>(index->d))) return {};
                return {index->id_map.begin(), index->id_map.end()};
            }

            void Backup(const std::filesystem::path& destination) override
            {
                std::lock_guard guard(m_mutex);
                RecoverCommitted();
                auto target = Open(destination);
                auto* backup = sqlite3_backup_init(target.get(), "main", m_db.get(), "main");
                if (!backup) Fail(target.get(), "begin database backup");
                const int step = sqlite3_backup_step(backup, -1);
                const int finish = sqlite3_backup_finish(backup);
                if (step != SQLITE_DONE || finish != SQLITE_OK) Fail(target.get(), "database backup");
            }

            void BackupVectorFiles(const std::filesystem::path& directory,
                                   const std::vector<std::string>& collections) override
            {
                std::lock_guard guard(m_mutex);
                RecoverCommitted();
                for (const auto& collection : collections)
                {
                    const auto path = IndexPath(collection);
                    std::filesystem::copy_file(path, directory / path.filename(),
                                               std::filesystem::copy_options::overwrite_existing);
                }
            }

            void PrepareVectorFiles(const std::vector<std::string>& collections) override
            {
                Write([&](IDatabaseTransaction& view) {
                    auto& tx = static_cast<Transaction&>(view);
                    auto* db = m_db.get();
                    const bool migrate = !Read(db, "SELECT 1 FROM sqlite_master WHERE type='table' "
                                                   "AND name='_sesame_vectors'").empty();
                    for (const auto& collection : collections)
                    {
                        if (!std::filesystem::exists(IndexPath(collection))) tx.changes[collection];
                        if (!migrate) continue;
                        auto stmt = Prepare(db, "SELECT id, dimensions, embedding FROM _sesame_vectors "
                                                "WHERE collection=? ORDER BY id", {collection});
                        int status;
                        while ((status = sqlite3_step(stmt.get())) == SQLITE_ROW)
                        {
                            const auto dimensions = sqlite3_column_int(stmt.get(), 1);
                            const auto bytes = sqlite3_column_bytes(stmt.get(), 2);
                            if (dimensions <= 0 || static_cast<std::size_t>(bytes) !=
                                static_cast<std::size_t>(dimensions) * sizeof(float))
                                throw std::runtime_error("invalid legacy vector dimension");
                            std::vector<float> embedding(dimensions);
                            std::memcpy(embedding.data(), sqlite3_column_blob(stmt.get(), 2), bytes);
                            tx.UpsertVector(collection, sqlite3_column_int64(stmt.get(), 0), embedding);
                        }
                        if (status != SQLITE_DONE) Fail(db, "migrate vectors");
                    }
                    if (migrate) Run(db, "DROP TABLE _sesame_vectors");
                    return true;
                });
            }

        private:
            std::filesystem::path IndexPath(const std::string& collection) const
            {
                if (collection.empty() || collection.find_first_not_of(
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") != std::string::npos)
                    throw std::invalid_argument("invalid vector collection name");
                return m_directory / (collection + ".index");
            }

            bool InstallStaged()
            {
                auto* db = m_db.get();
                const auto rows = Read(db, "SELECT collection FROM _sesame_index_commits");
                for (const auto& row : rows)
                {
                    const auto collection = std::get<std::string>(row.at("collection"));
                    const auto path = IndexPath(collection);
                    auto pending = path;
                    pending += ".pending";
                    if (std::filesystem::exists(pending))
                    {
                        if (!MoveFileExW(pending.c_str(), path.c_str(),
                                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                            FileError(path);
                    }
                    else if (!std::filesystem::exists(path))
                    {
                        FileError(path);
                    }
                    m_indexes.erase(collection);
                }
                if (!rows.empty()) Run(db, "DELETE FROM _sesame_index_commits");
                return !rows.empty();
            }

            void RecoverCommitted()
            {
                auto* db = m_db.get();
                if (Read(db, "SELECT 1 FROM _sesame_index_commits LIMIT 1").empty()) return;
                Run(db, "BEGIN IMMEDIATE");
                try
                {
                    InstallStaged();
                    Run(db, "COMMIT");
                }
                catch (...)
                {
                    sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
                    throw;
                }
            }

            void CheckVectorFiles()
            {
                RecoverCommitted();
                const auto version = std::get<std::int64_t>(Read(m_db.get(), "PRAGMA data_version")
                                                             .front().at("data_version"));
                if (version != m_dataVersion)
                {
                    m_indexes.clear();
                    m_dataVersion = version;
                }
            }

            const faiss::IndexIDMap* LoadIndex(const std::string& collection)
            {
                const auto found = m_indexes.find(collection);
                if (found != m_indexes.end()) return found->second.get();
                const auto path = IndexPath(collection);
                if (!std::filesystem::exists(path)) return nullptr;
                return m_indexes.emplace(collection, ReadIndex(path)).first->second.get();
            }

            void Stage(const Transaction& transaction)
            {
                for (const auto& [collection, changes] : transaction.changes)
                {
                    const auto path = IndexPath(collection);
                    const bool exists = std::filesystem::exists(path);
                    if (exists && changes.empty()) continue;
                    auto index = exists ? ReadIndex(path) : NewIndex(0);
                    if (!changes.empty())
                    {
                        std::vector<faiss::idx_t> removed;
                        removed.reserve(changes.size());
                        for (const auto& [id, embedding] : changes) removed.push_back(id);
                        if (index->ntotal != 0)
                        {
                            faiss::IDSelectorBatch selector(removed.size(), removed.data());
                            index->remove_ids(selector);
                        }
                        for (const auto& [id, embedding] : changes)
                        {
                            if (embedding.empty()) continue;
                            if (index->ntotal == 0 && index->d != static_cast<int>(embedding.size()))
                                index = NewIndex(static_cast<int>(embedding.size()));
                            if (index->d != static_cast<int>(embedding.size()))
                                throw std::runtime_error("mixed vector dimensions in " + collection);
                            const faiss::idx_t label = id;
                            index->add_with_ids(1, embedding.data(), &label);
                        }
                    }
                    auto pending = path;
                    pending += ".pending";
                    SaveIndex(pending, *index);
                    Run(m_db.get(), "INSERT INTO _sesame_index_commits VALUES (?)", {collection});
                }
            }

            Connection m_db;
            std::filesystem::path m_directory;
            std::mutex m_mutex;
            std::int64_t m_dataVersion = -1;
            std::map<std::string, Index> m_indexes;
        };
    }

    std::shared_ptr<IDatabase> OpenPluginDatabase(const std::filesystem::path& file)
    {
        const auto path = std::filesystem::weakly_canonical(std::filesystem::absolute(file));
        std::filesystem::create_directories(path.parent_path());
        static std::mutex mutex;
        static std::map<std::filesystem::path, std::weak_ptr<IDatabase>> databases;
        std::lock_guard guard(mutex);
        auto& entry = databases[path];
        if (auto existing = entry.lock()) return existing;
        auto database = std::make_shared<PluginDatabase>(path);
        entry = database;
        return database;
    }
}
