#pragma once

#include "db_query_exception.h"

#include <string>
#include <algorithm>
#include <vector>
#include <filesystem>
#include <format>
#include <memory>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <iterator>
#include <set>

#include "db_storage.h"
#include "db_sql_parser.h"
#include "db_read.h"
#include "db_catalog.h"

using TableId = std::uint32_t;

struct ColumnContext
{
    Column column;
    std::uint32_t pos;
};

struct ResolvedColumn
{
    const ColumnContext &context;
    std::uint32_t scopeDepth;
};

struct TableContext
{
    std::string tableName;
    // The visible qualifier: the explicit alias, or the table name if absent.
    std::string alias;
    std::vector<ColumnContext> columns;
    std::vector<BoundConstraint> constraints;
};

using OuterColumns = std::set<std::pair<std::uint32_t, ColumnId>>;

struct BindContext
{
private:
    std::size_t columnCount_{0};
    std::vector<TableContext> tables_;
    const BindContext *parent_{nullptr};

    ResolvedColumn resolved(const ColumnContext &column, std::uint32_t depth) const
    {
        // A grandparent reference also makes the intervening query correlated.
        const BindContext *scope = this;
        for (auto remaining = depth; remaining > 0; --remaining, scope = scope->parent_)
            scope->outerColumns.emplace(remaining, column.pos);
        return ResolvedColumn{column, depth};
    }

    std::size_t tableIndex(const std::string &qualifier) const
    {

        auto it = std::find_if(tables_.begin(), tables_.end(), [&](const TableContext &table)
                               { return table.alias == qualifier; });
        if (it != tables_.end())
        {
            return std::distance(tables_.begin(), it);
        }
        throw QueryException(QueryErrorCode::Validation, "Unknown table: " + qualifier);
    }

public:
    explicit BindContext(const BindContext *parent = nullptr)
        : parent_(parent)
    {
    }
    void insert(
        const std::string &tableName,
        const std::optional<std::string> &alias,
        const std::vector<Column> &columns,
        const std::vector<BoundConstraint> &constraints = {})
    {
        const std::string qualifier = alias.value_or(tableName);
        if (resolveTable(qualifier))
            throw QueryException(QueryErrorCode::Validation, "Duplicate table alias: " + qualifier);
        if (columns.size() > std::numeric_limits<std::uint32_t>::max() - columnCount_)
            throw QueryException(QueryErrorCode::Validation, "Too many columns in binding context");

        TableContext table{
            .tableName = tableName,
            .alias = qualifier,
            .columns = {},
            .constraints = constraints};
        table.columns.reserve(columns.size());
        for (const auto &column : columns)
        {
            // Expression positions address the full FROM row. Schema column
            // indices remain local to their stored table.
            table.columns.push_back({.column = column,
                                     .pos = static_cast<std::uint32_t>(columnCount_ + column.columnIndex)});
        }
        tables_.push_back(std::move(table));
        columnCount_ += columns.size();
    }

    void insert(
        const std::string &tableName,
        const std::optional<std::string> &alias,
        const HeaderPage &schema)
    {
        insert(tableName, alias, schema.columns, schema.constraints);
    }

    mutable OuterColumns outerColumns;

    ResolvedColumn resolveScopedColumn(
        const std::vector<std::string> &parts) const
    {
        if (parts.size() != 1 && parts.size() != 2)
        {
            throw QueryException(
                QueryErrorCode::Validation,
                "Unsupported column reference");
        }

        const BindContext *current = this;
        std::uint32_t depth = 0;

        while (current)
        {
            if (parts.size() == 2)
            {
                // Qualified column reference.
                if (current->resolveTable(parts[0]))
                {
                    return resolved(current->resolveColumnContext(parts[1], parts[0]), depth);
                }
            }
            else
            {
                // Unqualified column reference.
                const ColumnContext *match = nullptr;

                for (const auto &table : current->tables_)
                {
                    for (const auto &column : table.columns)
                    {
                        if (column.column.name == parts[0])
                        {
                            if (match)
                            {
                                throw QueryException(
                                    QueryErrorCode::Validation,
                                    "Ambiguous column name: " + parts[0]);
                            }

                            match = &column;
                        }
                    }
                }

                if (match)
                {
                    return resolved(*match, depth);
                }
            }

            current = current->parent_;
            ++depth;
        }

        if (parts.size() == 2)
            throw QueryException(QueryErrorCode::Validation, "Unknown table: " + parts[0]);
        throw QueryException(
            QueryErrorCode::Validation,
            "Unknown column: " + parts.back());
    }

    bool resolveTable(const std::string &qualifier) const
    {
        return std::any_of(tables_.begin(), tables_.end(), [&](const TableContext &table)
                           { return table.alias == qualifier; });
    }

    std::tuple<std::string, std::string> resolveColumnName(
        const std::vector<std::string> &parts) const
    {
        if (parts.size() == 1)
        {
            const TableContext *matchingTable = nullptr;
            for (const auto &table : tables_)
            {
                for (const auto &column : table.columns)
                {
                    if (column.column.name == parts[0])
                    {
                        if (matchingTable)
                            throw QueryException(QueryErrorCode::Validation, "Ambiguous column name: " + parts[0]);
                        matchingTable = &table;
                    }
                }
            }
            if (!matchingTable)
                throw QueryException(QueryErrorCode::Validation, "Unknown column: " + parts[0]);
            return {parts[0], matchingTable->alias};
        }
        if (parts.size() == 2)
        {
            const auto &table = tables_[tableIndex(parts[0])];
            return {parts[1], table.alias};
        }
        throw QueryException(QueryErrorCode::Validation, "Unsupported column reference");
    }

    const std::vector<ColumnContext> &getColumns(const std::string &qualifier) const
    {
        return tables_[tableIndex(qualifier)].columns;
    }

    std::vector<ColumnContext> wildCardSelect() const
    {
        std::vector<ColumnContext> columns;
        columns.reserve(columnCount_);
        for (const auto &table : tables_)
            columns.insert(columns.end(), table.columns.begin(), table.columns.end());
        return columns;
    }

    std::vector<ResolvedColumn> qualifiedWildCardSelect(const std::string &qualifier) const
    {
        std::uint32_t depth = 0;
        for (auto scope = this; scope; scope = scope->parent_, ++depth)
        {
            if (scope->resolveTable(qualifier))
            {
                std::vector<ResolvedColumn> result;
                for (const auto &column : scope->getColumns(qualifier))
                    result.push_back(resolved(column, depth));
                return result;
            }
        }
        throw QueryException(QueryErrorCode::Validation, "Unknown table qualifier in wildcard");
    }

    const ColumnContext &selectItem(const std::vector<std::string> &parts) const
    {
        const auto [name, qualifier] = resolveColumnName(parts);
        return resolveColumnContext(name, qualifier);
    }

    const ColumnContext &resolveColumnContext(const std::string &name, const std::string &qualifier) const
    {
        const auto &columns = getColumns(qualifier);
        const auto matchesName = [&](const ColumnContext &c)
        {
            return c.column.name == name;
        };

        const auto first = std::find_if(columns.begin(), columns.end(), matchesName);
        if (first == columns.end())
            throw QueryException(QueryErrorCode::Validation,
                                 std::format("Unknown column '{}.{}'", qualifier, name));

        if (std::find_if(std::next(first), columns.end(), matchesName) != columns.end())
            throw QueryException(QueryErrorCode::Validation,
                                 std::format("Ambiguous column '{}.{}'", qualifier, name));

        return *first;
    }

    ColumnContext &resolveColumnContext(const std::string &name, const std::string &qualifier)
    {
        auto &columns = tables_[tableIndex(qualifier)].columns;
        const auto matchesName = [&](const ColumnContext &c)
        {
            return c.column.name == name;
        };

        const auto first = std::find_if(columns.begin(), columns.end(), matchesName);
        if (first == columns.end())
            throw QueryException(QueryErrorCode::Validation,
                                 std::format("Unknown column '{}.{}'", qualifier, name));

        if (std::find_if(std::next(first), columns.end(), matchesName) != columns.end())
            throw QueryException(QueryErrorCode::Validation,
                                 std::format("Ambiguous column '{}.{}'", qualifier, name));

        return *first;
    }

    const ColumnContext &resolveColumnContext(std::uint32_t columnId, const std::string &qualifier) const
    {
        const auto &columns = getColumns(qualifier);
        const auto column = std::find_if(columns.begin(), columns.end(), [&](const ColumnContext &c)
                                         { return c.column.columnIndex == columnId; });
        if (column == columns.end())
            throw std::runtime_error(std::format("Unknown column '{}.{}'", qualifier, columnId));
        return *column;
    }

    bool resolveColumnExists(const std::string &name, const std::string &qualifier)
    {
        auto &columns = tables_[tableIndex(qualifier)].columns;
        const auto column = std::find_if(columns.begin(), columns.end(), [&](const ColumnContext &c)
                                         { return c.column.name == name; });
        if (column == columns.end())
            return false;
        return true;
    }

    const Column &resolveColumn(const std::string &name, const std::string &qualifier) const
    {
        return resolveColumnContext(name, qualifier).column;
    }

    Column &resolveColumn(const std::string &name, const std::string &qualifier)
    {
        return resolveColumnContext(name, qualifier).column;
    }

    const Column &resolveColumn(std::uint32_t columnId, const std::string &qualifier) const
    {
        return resolveColumnContext(columnId, qualifier).column;
    }

    const std::vector<BoundConstraint> &getConstraints(const std::string &qualifier) const
    {
        return tables_[tableIndex(qualifier)].constraints;
    }

    void insertConstraints(const std::vector<BoundConstraint> &constraints, const std::string &qualifier)
    {
        auto &stored = tables_[tableIndex(qualifier)].constraints;
        stored.insert(stored.end(), constraints.begin(), constraints.end());
    }

    const BoundConstraint &resolveConstraint(const std::string &name, const std::string &qualifier) const
    {
        const auto &constraints = getConstraints(qualifier);
        const auto constraint = std::find_if(constraints.begin(), constraints.end(), [&](const BoundConstraint &c)
                                             { return std::visit([&](const auto &value)
                                                                 { return value.constraintName == name; }, c); });
        if (constraint == constraints.end())
            throw QueryException(QueryErrorCode::Validation, std::format("Unknown constraint '{}.{}'", qualifier, name));
        return *constraint;
    }

    bool resolveConstraintExists(const std::string &name, const std::string &qualifier) const
    {
        const auto &constraints = getConstraints(qualifier);
        const auto constraint = std::find_if(constraints.begin(), constraints.end(), [&](const BoundConstraint &c)
                                             { return std::visit([&](const auto &value)
                                                                 { return value.constraintName == name; }, c); });
        if (constraint == constraints.end())
            return false;
        return true;
    }

    const BoundDefaultConstraintExpr *findDefaultConstraint(ColumnId columnId, const std::string &qualifier) const
    {
        for (const auto &constraint : getConstraints(qualifier))
        {
            const auto *defaultConstraint = std::get_if<BoundDefaultConstraintExpr>(&constraint);
            if (defaultConstraint && defaultConstraint->columnId == columnId)
                return defaultConstraint;
        }
        return nullptr;
    }

    bool hasDefaultConstraint(ColumnId columnId, const std::string &qualifier) const
    {
        return findDefaultConstraint(columnId, qualifier) != nullptr;
    }

    const BoundDefaultConstraintExpr &getDefaultConstraint(ColumnId columnId, const std::string &qualifier) const
    {
        const auto *constraint = findDefaultConstraint(columnId, qualifier);
        if (!constraint)
            throw std::runtime_error("No default constraint found for column");
        return *constraint;
    }
};

struct BoundTableRef;
struct BoundNamedTableRef
{
    std::string tableName;
    std::optional<std::string> alias;

    explicit BoundNamedTableRef(std::string tableName, std::optional<std::string> alias = std::nullopt)
        : tableName(std::move(tableName)), alias(std::move(alias))
    {
    }
};

struct BoundForeignKeyReference
{
    std::unique_ptr<BoundTableRef> tableName;
    std::vector<ColumnId> columns;
    explicit BoundForeignKeyReference(std::unique_ptr<BoundTableRef> tableName, std::vector<ColumnId> columns)
        : tableName(std::move(tableName)),
          columns(std::move(columns))
    {
    }
};

struct BoundJoinTableRef
{
    std::unique_ptr<BoundTableRef> left;
    std::unique_ptr<BoundTableRef> right;
    JoinType type;
    std::unique_ptr<BoundExpr> condition;

    BoundJoinTableRef(
        std::unique_ptr<BoundTableRef> left,
        std::unique_ptr<BoundTableRef> right,
        JoinType type,
        std::unique_ptr<BoundExpr> condition) :

                                                left(std::move(left)),
                                                right(std::move(right)),
                                                type(type),
                                                condition(std::move(condition))
    {
    }
};
struct BoundSelect;
struct BoundDerivedTableRef
{
    std::unique_ptr<BoundSelect> query;
    std::string alias;

    BoundDerivedTableRef(std::unique_ptr<BoundSelect> query, std::string alias)
        : query(std::move(query)), alias(std::move(alias))
    {
    }
};

struct BoundTableRef
{
    std::variant<
        BoundNamedTableRef,
        BoundJoinTableRef,
        BoundDerivedTableRef>
        value;
};

struct BoundTableResult
{
    BoundTableRef table;
    BindContext context;
};

struct BoundInsert
{
    std::string tableName;
    std::vector<Row> rows; // values ordered by HeaderPage.columns[columnIndex]
};

struct BoundSelectItem
{
    std::unique_ptr<BoundExpr> expr;
    std::string outputName;
};

struct BoundOrderByItem
{
    std::unique_ptr<BoundExpr> expr;
    ColumnOrdering colOrdering;
    NullOrdering nullOrdering;
};

struct BoundSelect
{
    OuterColumns outerColumns{};
    // std::string tableName;
    bool distinct = false;

    std::vector<BoundSelectItem> projections;

    std::unique_ptr<BoundTableRef> from;

    std::unique_ptr<BoundExpr> where;

    std::vector<std::unique_ptr<BoundExpr>> groupBy;

    std::unique_ptr<BoundExpr> having;

    std::vector<std::unique_ptr<BoundOrderByItem>> orderBy;

    std::optional<std::int64_t> limit;

    std::optional<std::int64_t> offset;
};

struct BoundExistsSubqueryExpr : BoundExpr
{
    std::shared_ptr<const BoundSelect> query;

    explicit BoundExistsSubqueryExpr(std::shared_ptr<const BoundSelect> query)
        : BoundExpr(BoundExprKind::ExistsSubquery, DataType::Boolean),
          query(std::move(query))
    {
    }

    std::unique_ptr<BoundExpr> clone() const override
    {
        return std::make_unique<BoundExistsSubqueryExpr>(query);
    }
};

struct BoundInSubqueryExpr : BoundExpr
{
    std::shared_ptr<const BoundSelect> query;
    std::unique_ptr<BoundExpr> operand;

    BoundInSubqueryExpr(std::unique_ptr<BoundExpr> operand, std::shared_ptr<const BoundSelect> query)
        : BoundExpr(BoundExprKind::InSubquery, DataType::Boolean),
          query(std::move(query)), operand(std::move(operand))
    {
    }

    std::unique_ptr<BoundExpr> clone() const override
    {
        return std::make_unique<BoundInSubqueryExpr>(operand->clone(), query);
    }
};

struct BoundScalarSubqueryExpr : BoundExpr
{
    std::shared_ptr<const BoundSelect> query;

    explicit BoundScalarSubqueryExpr(std::shared_ptr<const BoundSelect> query)
        : BoundExpr(BoundExprKind::ScalarSubquery, query->projections.front().expr->type()),
          query(std::move(query))
    {
    }

    std::unique_ptr<BoundExpr> clone() const override
    {
        return std::make_unique<BoundScalarSubqueryExpr>(query);
    }
};

struct BoundDelete
{
    std::unique_ptr<BoundTableRef> from;
    std::unique_ptr<BoundExpr> where;
};

struct BoundCreateTable
{
    std::string tableName;
    std::vector<Column> columns;
    std::vector<BoundConstraint> constraints;
};

struct BoundDropTable
{
    std::vector<std::string> tableNames;
    bool cascade;
};

struct BoundDropIndex
{
    std::string indexName;
};

struct BoundTruncateTable
{
    std::vector<std::string> tableNames;
    bool cascade;
};

struct BoundCreateIndex
{
    std::string tableName;
    std::string name;
    std::vector<ColumnId> columnIds;
    bool unique;
};

struct BoundRenameTableAction
{
    std::string oldName;
    std::string newName;
};
struct BoundRenameColumnAction
{
    std::string oldName;
    std::string newName;
    ColumnId colId;
};

struct BoundAddColumnAction
{
    Column column;
    std::vector<BoundConstraint> constraints;
};
struct BoundAddConstraintAction
{
    BoundConstraint constraint;
};
struct BoundDropColumnAction
{
    Column column;
    bool cascade = false;
};
struct BoundDropConstraintAction
{
    std::string constraintName;
};

using BoundAlterTableAction = std::variant<
    BoundRenameTableAction,
    BoundRenameColumnAction,
    BoundAddColumnAction,
    BoundAddConstraintAction,
    BoundDropColumnAction,
    BoundDropConstraintAction>;

struct BoundAlterTable
{
    std::string name;

    BoundAlterTableAction action;
};

struct BoundAssignment
{
    ColumnId columnId;
    std::unique_ptr<BoundExpr> expr;
};

struct BoundUpdate
{
    std::string tableName;
    std::vector<BoundAssignment> assignments;
    std::unique_ptr<BoundExpr> where;
};

using BoundQuery = std::variant<BoundSelect, BoundInsert, BoundDelete, BoundCreateTable, BoundCreateIndex, BoundUpdate,
                                BoundDropTable, BoundDropIndex, BoundTruncateTable, BoundAlterTable>;

enum class SerializedExprType : std::uint8_t
{
    ColumnReference,
    Literal,
    Binary,
    Unary
};

class QueryValidator
{
public:
    explicit QueryValidator(const Catalog &catalog, const BindContext *parentContext = nullptr);

    BoundQuery validate(const Statement &statement);

    // Shared by INSERT binding and validation of ADD COLUMN backfills.
    static Value convertForColumn(const Value &value, const Column &targetColumn);

private:
    const Catalog &catalog_;
    BindContext bContext_{};

    BoundSelect validateStatement(const SelectStatement &statement);
    BoundInsert validateStatement(const InsertStatement &statement);
    BoundDelete validateStatement(const DeleteStatement &statement);
    BoundUpdate validateStatement(const UpdateStatement &statement);
    BoundCreateTable validateStatement(const CreateTableStatement &statement);
    BoundCreateIndex validateStatement(const CreateIndexStatement &statement);

    BoundDropTable validateStatement(const DropTableStatement &statement);
    BoundDropIndex validateStatement(const DropIndexStatement &statement);
    BoundTruncateTable validateStatement(const TruncateTableStatement &statement);

    BoundAlterTable validateStatement(const AlterTableStatement &statement);

    BoundTableRef bindTableRef(const TableRef &tableRef);
    BoundConstraint bindConstraintExpr(const ConstraintExpr &expr, const std::string &tableName);
    std::unique_ptr<BoundExpr> bindExpr(
        const Expr &expr,
        bool allowAggregates = false) const;
    Column bindColumnDefinition(
        const ColumnDefExpr &colDef,
        std::uint32_t columnIndex);
    // const Column &resolveColumn(
    //     const HeaderPage &schema,
    //     const std::string &columnName) const;

    std::int64_t getLiteralValue(const Expr &expr);

    Value bindLiteralValue(
        const Expr &expr,
        const Column &targetColumn) const;

    BindContext createBindContext(const std::string &name) const
    {
        BindContext bindContext{};
        bindContext.insert(name, std::nullopt, catalog_.getTableHeader(name));
        return bindContext;
    }

    DataType
    binaryResultType(
        BinaryOperator op,
        DataType leftType,
        DataType rightType);
};
