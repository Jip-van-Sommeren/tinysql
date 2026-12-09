#pragma once

#include "db_query_result.h"
#include "db_query_validator.h"
#include "db_index_codec.h"
#include <variant>
#include <functional>
#include <type_traits>
#include <unordered_set>
#include <unordered_map>
#include <cmath>
#include <cstdint>

class SelectExecutor;
class Table;
class StorageEngine;

using RowView = std::span<const Value>;

struct ValueEqual
{
    bool operator()(const Value &a, const Value &b) const
    {
        if (a.index() != b.index())
        {
            return false;
        }

        return compareValue(a, b) == 0;
    }
};

struct ValueHash
{
    std::size_t operator()(const Value &value) const
    {
        const auto hash = std::visit(
            [](const auto &v) -> std::size_t
            {
                using T = std::decay_t<decltype(v)>;

                if constexpr (std::is_same_v<T, std::monostate>)
                {
                    return 0;
                }
                else if constexpr (std::is_same_v<T, DecimalValue>)
                {
                    const auto normalized = normalizeDecimal(v);

                    return hashCombine(
                        std::hash<std::int64_t>{}(normalized.coefficient),
                        std::hash<std::uint32_t>{}(normalized.scale));
                }
                else if constexpr (std::is_same_v<T, std::float32_t>)
                {
                    if (std::isnan(v))
                    {
                        return 0;
                    }

                    return std::hash<float>{}(static_cast<float>(v));
                }
                else if constexpr (std::is_same_v<T, std::float64_t>)
                {
                    if (std::isnan(v))
                    {
                        return 0;
                    }

                    return std::hash<double>{}(static_cast<double>(v));
                }
                else if constexpr (std::is_same_v<T, DateValue>)
                {
                    return std::hash<std::int32_t>{}(v.daysSinceEpoch);
                }
                else if constexpr (std::is_same_v<T, DateTimeOffsetValue>)
                {
                    return std::hash<std::int64_t>{}(v.msSinceEpoch);
                }
                else
                {
                    return std::hash<T>{}(v);
                }
            },
            value);

        return hashCombine(value.index(), hash);
    }

private:
    static std::size_t hashCombine(std::size_t a, std::size_t b)
    {
        return a ^ (b + 0x9e3779b9 + (a << 6) + (a >> 2));
    }

    static DecimalValue normalizeDecimal(DecimalValue value)
    {
        if (value.coefficient == 0)
        {
            return DecimalValue{0, 0};
        }

        while (value.scale > 0 && value.coefficient % 10 == 0)
        {
            value.coefficient /= 10;
            --value.scale;
        }

        return value;
    }
};

struct RowHash
{
    std::size_t operator()(RowView row) const
    {
        std::size_t hash{0};

        for (const Value &value : row)
        {
            hash ^= ValueHash{}(value) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
        }

        return hash;
    }
};

struct RowEqual
{
    bool operator()(RowView a, RowView b) const
    {
        return std::ranges::equal(a, b, ValueEqual{});
    }
};

using SubqueryResult = std::variant<Value, std::vector<Value>>;
using SubqueryCache = std::unordered_map<const BoundSelect *, SubqueryResult>;

struct EvaluationContext;

struct SubqueryContext
{
    const SelectExecutor &executor;
    StorageEngine &storage;
    SubqueryCache cache;
};

class SelectExecutor
{
public:
    QueryResult execute(const BoundSelect &select, StorageEngine &storageEngine, const EvaluationContext *outerFrame = nullptr) const;
    std::pair<std::vector<Row>, size_t> executeTableRef(
        const BoundTableRef &tableRef,
        StorageEngine &storageEngine, SubqueryContext *context = nullptr, const EvaluationContext *outerFrame = nullptr) const;
};

class QueryExecutor final
{
public:
    QueryExecutor(StorageEngine &storageEngine, const std::string &dbName)
        : storageEngine_(storageEngine), dbName_(dbName)
    {
    }

    QueryResult execute(const BoundQuery &query);

private:
    StorageEngine &storageEngine_;
    std::string dbName_;
    SelectExecutor selectExecutor_;

    QueryResult executeStatement(const BoundSelect &select);
    QueryResult executeStatement(const BoundInsert &insert);
    QueryResult executeStatement(const BoundDelete &del);
    QueryResult executeStatement(const BoundCreateTable &create);
    QueryResult executeStatement(const BoundUpdate &update);
    QueryResult executeStatement(const BoundCreateIndex &createIndex);

    QueryResult executeStatement(const BoundDropTable &dropTable);
    QueryResult executeStatement(const BoundDropIndex &dropIndex);
    QueryResult executeStatement(const BoundTruncateTable &truncateTable);

    QueryResult executeStatement(const BoundAlterTable &alterTable);
};
