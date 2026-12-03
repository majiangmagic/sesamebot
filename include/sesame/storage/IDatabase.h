#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace sesame
{
    using DatabaseBlob = std::vector<std::uint8_t>;
    using DatabaseValue = std::variant<std::nullptr_t, std::int64_t, double, std::string, DatabaseBlob>;
    using DatabaseParameters = std::vector<DatabaseValue>;
    using DatabaseRow = std::map<std::string, DatabaseValue>;
    using DatabaseRows = std::vector<DatabaseRow>;

    struct VectorHit
    {
        std::int64_t id;
        float score;
    };

    class IDatabaseTransaction
    {
    public:
        virtual ~IDatabaseTransaction() = default;
        virtual DatabaseRows Query(const std::string& sql, const DatabaseParameters& parameters = {}) = 0;
        virtual void Execute(const std::string& sql, const DatabaseParameters& parameters = {}) = 0;

        // Each collection is a separate FAISS file in the database directory.
        virtual void UpsertVector(const std::string& collection, std::int64_t id,
                                  const std::vector<float>& embedding) = 0;
        virtual void DeleteVector(const std::string& collection, std::int64_t id) = 0;
    };

    class IDatabase
    {
    public:
        virtual ~IDatabase() = default;

        virtual DatabaseRows Query(const std::string& sql, const DatabaseParameters& parameters = {}) = 0;
        // Call transaction methods from the callback. false or an exception rolls back the entire write.
        virtual bool Write(const std::function<bool(IDatabaseTransaction&)>& work) = 0;
        virtual std::vector<VectorHit> SearchVectors(const std::string& collection,
            const std::vector<float>& embedding, std::size_t limit,
            const std::vector<std::int64_t>* allowedIds = nullptr) = 0;
        virtual std::vector<std::int64_t> VectorIds(const std::string& collection, std::size_t dimensions = 0) = 0;
        virtual void Backup(const std::filesystem::path& destination) = 0;
        virtual void PrepareVectorFiles(const std::vector<std::string>& collections) = 0;
        virtual void BackupVectorFiles(const std::filesystem::path& directory,
                                       const std::vector<std::string>& collections) = 0;
    };
}
