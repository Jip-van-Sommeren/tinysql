#include "db_sql_parser.h"
#include "db_query_exception.h"

#include <limits>
#include <charconv>
#include <stdexcept>
#include <utility>
#include <chrono>
#include <cstdint>
#include <sstream>

namespace
{
    std::string_view dataTypeToString(DataType type)
    {
        switch (type)
        {
        case DataType::Text:
            return "TEXT";

        case DataType::SmallInt:
            return "SmallInt";

        case DataType::Int:
            return "INT";

        case DataType::BigInt:
            return "BIGINT";

        case DataType::Float:
            return "FLOAT";

        case DataType::Double:
            return "DOUBLE";

        case DataType::Decimal:
            return "DECIMAL";

        case DataType::Date:
            return "DATE";

        case DataType::DateTimeOffset:
            return "DATETIME";
        case DataType::Boolean:
            return "BOOLEAN";
        case DataType::Null:
            return "NULL";
        }

        return "UNKNOWN";
    }

    DataType dataTypeDefFromKeyword(const std::string &keyword)
    {
        if (keyword == "INT")
        {
            return DataType::Int;
        }

        if (keyword == "SMALLINT")
        {
            return DataType::SmallInt;
        }

        if (keyword == "TEXT" || keyword == "VARCHAR")
        {
            return DataType::Text;
        }

        if (keyword == "DATE")
        {
            return DataType::Date;
        }

        if (keyword == "DATETIME")
        {
            return DataType::DateTimeOffset;
        }

        if (keyword == "DATETIMEOFFSET")
        {
            return DataType::DateTimeOffset;
        }

        if (keyword == "DOUBLE")
        {
            return DataType::Double;
        }

        if (keyword == "FLOAT")
        {
            return DataType::Float;
        }

        if (keyword == "DECIMAL" || keyword == "NUMERIC")
        {
            return DataType::Decimal;
        }

        if (keyword == "BIGINT")
        {
            return DataType::BigInt;
        }

        if (keyword == "BOOLEAN")
        {
            return DataType::Boolean;
        }

        if (keyword == "NULL")
        {
            return DataType::Null;
        }

        throw QueryException(QueryErrorCode::Syntax, "Unknown data type: " + keyword);
    }

    // std::chrono::year_month_day date{
    // std::chrono::sys_days{
    //     std::chrono::days{value.daysSinceEpoch}
    // }

}

ColumnExpr::ColumnExpr(std::vector<std::string> parts)
    : Expr(ExprKind::ColumnReference),
      parts(std::move(parts)) {}

OrderByItem::OrderByItem(

    std::unique_ptr<Expr> expr, ColumnOrdering colOrdering, NullOrdering nullOrdering) : expr(std::move(expr)),
                                                                                         colOrdering(std::move(colOrdering)),
                                                                                         nullOrdering(std::move(nullOrdering))
{
}

NumberExpr::NumberExpr(NumberValue value)
    : Expr(ExprKind::Literal),
      value(value) {}

StringExpr::StringExpr(std::string value)
    : Expr(ExprKind::Literal),
      value(std::move(value)) {}

DateExpr::DateExpr(DateValue value)
    : Expr(ExprKind::Literal), value(value) {}

DateTimeOffsetExpr::DateTimeOffsetExpr(DateTimeOffsetValue value)
    : Expr(ExprKind::Literal), value(value) {}

std::ostream &operator<<(std::ostream &stream, const DateValue &value)
{
    return stream << std::chrono::year_month_day{
               std::chrono::sys_days{std::chrono::days{value.daysSinceEpoch}}};
}

std::ostream &operator<<(std::ostream &stream, const DateTimeOffsetValue &value)
{
    return stream << std::chrono::milliseconds{
               std::chrono::milliseconds{std::chrono::milliseconds{value.msSinceEpoch}}};
}

FunctionCallExpr::FunctionCallExpr(
    std::string name,
    std::vector<std::unique_ptr<Expr>> arguments,
    bool starArgument, bool distinct)
    : Expr(ExprKind::FunctionCall),
      name(std::move(name)),
      arguments(std::move(arguments)),
      starArgument(starArgument),
      distinct(distinct) {}

BinaryExpr::BinaryExpr(
    BinaryOperator op,
    std::unique_ptr<Expr> left,
    std::unique_ptr<Expr> right)
    : Expr(ExprKind::Binary),
      op(op),
      left(std::move(left)),
      right(std::move(right)) {}

UnaryExpr::UnaryExpr(
    UnaryOperator op,
    std::unique_ptr<Expr> operand)
    : Expr(ExprKind::Unary),
      op(op),
      operand(std::move(operand)) {}

DataTypeExpr::DataTypeExpr(
    DataType type,
    std::vector<std::unique_ptr<Expr>> typeArguments)
    : Expr(ExprKind::DataType),
      type(type),
      typeArguments(std::move(typeArguments)) {}

ColumnDefExpr::ColumnDefExpr(
    std::string columnName,
    std::unique_ptr<DataTypeExpr> dataType)
    : Expr(ExprKind::ColumnDefinition),
      columnName(std::move(columnName)),
      dataType(std::move(dataType)) {}

QualifiedWildcardSelectItem::QualifiedWildcardSelectItem(std::vector<std::string> qualifierParts)
    : qualifierParts(std::move(qualifierParts)) {}

ExprSelectItem::ExprSelectItem(
    std::unique_ptr<Expr> expr,
    std::string alias)
    : expr(std::move(expr)),
      alias(std::move(alias)) {}

NamedTableRef::NamedTableRef(std::string name, std::optional<std::string> alias)
    : name(std::move(name)), alias(std::move(alias)) {}

JoinTableRef::JoinTableRef(
    std::unique_ptr<TableRef> left,
    std::unique_ptr<TableRef> right,
    JoinType type,
    std::unique_ptr<Expr> condition)
    : left(std::move(left)),
      right(std::move(right)),
      type(type),
      condition(std::move(condition)) {}

SelectStatement::SelectStatement(
    bool distinct,
    std::vector<std::unique_ptr<SelectItem>> selectList,
    std::unique_ptr<TableRef> from,
    std::unique_ptr<Expr> where,
    std::vector<std::unique_ptr<Expr>> groupBy,
    std::unique_ptr<Expr> having,
    std::vector<std::unique_ptr<OrderByItem>> orderBy,
    std::unique_ptr<Expr> limit,
    std::unique_ptr<Expr> offset

    )
    : distinct(distinct),
      selectList(std::move(selectList)),
      from(std::move(from)),
      where(std::move(where)),
      groupBy(std::move(groupBy)),
      having(std::move(having)),
      orderBy(std::move(orderBy)),
      limit(std::move(limit)),
      offset(std::move(offset))

{
}

DeleteStatement::DeleteStatement(
    std::unique_ptr<TableRef> from,
    std::unique_ptr<Expr> where)
    : from(std::move(from)),
      where(std::move(where)) {}

// CreateTableStatement::CreateTableStatement(
//     std::string tableName,
//     std::vector<std::unique_ptr<ColumnDefExpr>> columns)
//     : tableName(std::move(tableName)),
//       columns(std::move(columns)),
//       constraints() {}

CreateTableStatement::CreateTableStatement(

    std::string tableName,
    std::vector<std::unique_ptr<ColumnDefExpr>> columns,      // column name and data type
    std::vector<std::unique_ptr<ConstraintExpr>> constraints) // foreign key references, etc. column level constraint in columndefexpr

    : tableName(std::move(tableName)),
      columns(std::move(columns)),
      constraints(std::move(constraints))
{
}

InsertStatement::InsertStatement(
    std::string tableName,
    std::vector<std::string> columns,
    std::vector<std::vector<std::unique_ptr<Expr>>> valuesList)
    : tableName(std::move(tableName)),
      columns(std::move(columns)),
      valuesList(std::move(valuesList)) {}

Assignment::Assignment(
    std::unique_ptr<ColumnExpr> target,
    std::unique_ptr<Expr> value)
    : target(std::move(target)),
      value(std::move(value)) {}

UpdateStatement::UpdateStatement(
    std::string tableName,
    std::vector<Assignment> assignments,
    std::unique_ptr<Expr> where)
    : tableName(std::move(tableName)),
      assignments(std::move(assignments)),
      where(std::move(where)) {}

Parser::Parser(std::vector<Token> tokens)
    : tokens(std::move(tokens)), pos(0) {}

Statement Parser::parseStatement()
{
    if (checkKeyword("SELECT"))
    {
        return parseSelectStatement();
    }
    if (checkKeyword("DELETE"))
    {
        return parseDeleteStatement();
    }
    if (checkKeyword("INSERT"))
    {
        return parseInsertStatement();
    }
    if (checkKeyword("UPDATE"))
    {
        return parseUpdateStatement();
    }
    if (checkKeyword("CREATE"))
    {
        if (checkKeyword("TABLE", 1))
        {
            return parseCreateTableStatement();
        }
        else if (checkKeyword("INDEX", 1))
        {
            return parseCreateIndexStatement(false);
        }
        else if (checkKeyword("UNIQUE", 1) && checkKeyword("INDEX", 2))
        {
            return parseCreateIndexStatement(true);
        }
    }

    if (checkKeyword("DROP"))
    {
        if (checkKeyword("TABLE", 1))
        {
            return parseDropTableStatement();
        }
        else if (checkKeyword("INDEX", 1))
        {
            return parseDropIndexStatement();
        }
    }

    if (checkKeyword("TRUNCATE"))
        return parseTruncateTableStatement();

    if (checkKeyword("ALTER"))
        return parseAlterTableStatement();

    throw QueryException(QueryErrorCode::Syntax, "Expected SQL statement, got: " + peek().text);
}

AlterTableStatement Parser::parseAlterTableStatement()
{
    expectKeyword("ALTER");
    expectKeyword("TABLE");
    auto tableNameToken = expect(TokenType::Identifier);
    auto tableName{std::move(tableNameToken.text)};
    if (matchKeyword("RENAME"))
    {
        if (matchKeyword("TO"))
        {
            auto newTableNameToken = expect(TokenType::Identifier);
            auto newTableName{std::move(newTableNameToken.text)};
            RenameTableAction renameTableAction{tableName, newTableName};
            return {tableName, renameTableAction};
        }
        if (matchKeyword("COLUMN"))
        {
            auto oldColumnNameToken = expect(TokenType::Identifier);
            auto oldColumnName{std::move(oldColumnNameToken.text)};
            expectKeyword("TO");
            auto newColumnNameToken = expect(TokenType::Identifier);
            auto newColumnName{std::move(newColumnNameToken.text)};
            return {tableName, RenameColumnAction{oldColumnName, newColumnName}};
        }
        throw QueryException(QueryErrorCode::Syntax, "Expected TO or COLUMN after RENAME, found: " + peek().text);
    }
    if (matchKeyword("ADD"))
    {
        if (matchKeyword("COLUMN"))
        {

            return AlterTableStatement{
                tableName, AddColumnAction{parseColumnDefinition()}};
        }
        if (matchKeyword("CONSTRAINT"))
        {
            auto constraintNameToken = expect(TokenType::Identifier);
            auto constraintName{std::move(constraintNameToken.text)};
            // only check constraint for now;
            expectKeyword("CHECK");
            expect(TokenType::LeftParen);

            auto condition = parseExpression();

            expect(TokenType::RightParen);

            auto constraint = std::make_unique<CheckConstraintExpr>(
                std::move(condition));

            constraint->constraintName = std::move(constraintName);

            return AlterTableStatement{
                tableName,
                AddConstraintAction{std::move(constraint)}};
        }
        throw QueryException(QueryErrorCode::Syntax, "Expected COLUMN or CONSTRAINT after ADD, found: " + peek().text);
    }

    if (matchKeyword("DROP"))
    {
        if (matchKeyword("COLUMN"))
        {
            auto columnNameToken = expect(TokenType::Identifier);
            auto columnName{std::move(columnNameToken.text)};
            auto cascade{false};
            if (matchKeyword("CASCADE"))
                cascade = true;

            return AlterTableStatement{
                tableName, DropColumnAction{columnName, cascade}};
        }
        if (matchKeyword("CONSTRAINT"))
        {
            auto constraintNameToken = expect(TokenType::Identifier);
            auto constraintName{std::move(constraintNameToken.text)};

            return AlterTableStatement{
                tableName, DropConstraintAction{constraintName}};
        }
        throw QueryException(QueryErrorCode::Syntax, "Expected COLUMN or CONSTRAINT after DROP, found: " + peek().text);
    }

    throw QueryException(QueryErrorCode::Syntax, "Expected RENAME, ADD, DROP, or ALTER found: " + peek().text);
}

DropTableStatement Parser::parseDropTableStatement()
{
    expectKeyword("DROP");

    expectKeyword("TABLE");

    auto tableNameToken = expect(TokenType::Identifier);
    std::vector<std::string> tableNames{};
    tableNames.push_back(std::move(tableNameToken.text));

    while (match(TokenType::Comma))
    {
        tableNames.push_back(expect(TokenType::Identifier).text);
    }
    auto cascade{false};
    if (matchKeyword("CASCADE"))
        cascade = true;
    finishStatement();
    return DropTableStatement{std::move(tableNames), cascade};
}

DropIndexStatement Parser::parseDropIndexStatement()
{
    expectKeyword("DROP");

    expectKeyword("INDEX");

    auto indexNameToken = expect(TokenType::Identifier);
    std::string indexName = std::move(indexNameToken.text);
    finishStatement();
    return DropIndexStatement{std::move(indexName)};
}

TruncateTableStatement Parser::parseTruncateTableStatement()
{
    expectKeyword("TRUNCATE");

    expectKeyword("TABLE");

    auto tableNameToken = expect(TokenType::Identifier);
    std::vector<std::string> tableNames{};
    tableNames.push_back(std::move(tableNameToken.text));

    while (match(TokenType::Comma))
    {
        tableNames.push_back(expect(TokenType::Identifier).text);
    }
    auto cascade{false};
    if (matchKeyword("CASCADE"))
        cascade = true;
    finishStatement();
    return TruncateTableStatement{std::move(tableNames), cascade};
}

std::int32_t Parser::dateToDays(const std::string &text)
{
    std::istringstream input{text};
    std::chrono::year_month_day date{};

    std::chrono::from_stream(input, "%F", date);

    if (input.fail() || !date.ok() ||
        input.peek() != std::char_traits<char>::eof())
    {
        throw QueryException(QueryErrorCode::Validation, "Invalid date: " + text);
    }

    return static_cast<std::int32_t>(
        std::chrono::sys_days{date}.time_since_epoch().count());
}

std::int64_t Parser::dateTimeToMilliseconds(const std::string &text)
{
    std::istringstream input{text};
    std::chrono::sys_time<std::chrono::milliseconds> datetime{};

    std::chrono::from_stream(input, "%F %H:%M:%S", datetime);

    if (input.fail() ||
        input.peek() != std::char_traits<char>::eof())
    {
        throw QueryException(
            QueryErrorCode::Validation,
            "Invalid datetime: " + text);
    }

    return static_cast<std::int64_t>(
        datetime.time_since_epoch().count());
}

std::pair<std::int64_t, std::int32_t>
Parser::dateTimeOffsetToMilliseconds(const std::string &text)
{
    using namespace std::chrono;

    sys_time<milliseconds> datetime{};
    minutes offset{};

    // First try a datetime with an explicit offset.
    {
        std::istringstream input{text};
        from_stream(input, "%F %H:%M:%S%Ez", datetime,
                    static_cast<std::string *>(nullptr), &offset);

        if (!input.fail() &&
            input.peek() == std::char_traits<char>::eof())
        {
            return {
                static_cast<std::int64_t>(
                    datetime.time_since_epoch().count()),
                static_cast<std::int32_t>(offset.count())};
        }
    }

    // Otherwise require a complete datetime without an offset.
    std::istringstream input{text};
    local_time<milliseconds> local{};
    from_stream(input, "%F %H:%M:%S", local);

    if (input.fail() ||
        input.peek() != std::char_traits<char>::eof())
    {
        throw QueryException(
            QueryErrorCode::Validation, "Invalid datetime: " + text);
    }

    const auto *zone = current_zone();
    const auto info = zone->get_info(local);

    if (info.result != local_info::unique)
    {
        throw QueryException(
            QueryErrorCode::Validation,
            "Ambiguous or nonexistent local datetime; "
            "provide an explicit offset: " +
                text);
    }

    datetime = zone->to_sys(local);
    offset = duration_cast<minutes>(info.first.offset);

    // Some historical timezone offsets include seconds.
    if (offset != info.first.offset)
    {
        throw QueryException(
            QueryErrorCode::Validation,
            "Local UTC offset cannot be represented "
            "in whole minutes: " +
                text);
    }

    return {
        static_cast<std::int64_t>(
            datetime.time_since_epoch().count()),
        static_cast<std::int32_t>(offset.count())};
}

CreateIndexStatement Parser::parseCreateIndexStatement(bool unique)
{
    expectKeyword("CREATE");
    if (unique)
    {
        expectKeyword("UNIQUE");
    }
    expectKeyword("INDEX");

    auto indexNameToken = expect(TokenType::Identifier);
    std::string indexName = std::move(indexNameToken.text);

    expectKeyword("ON");

    auto tableNameToken = expect(TokenType::Identifier);
    std::string tableName = std::move(tableNameToken.text);

    expect(TokenType::LeftParen);

    std::vector<std::unique_ptr<ColumnExpr>> columns;
    columns.push_back(parseIdentifierColumnExpr());

    while (match(TokenType::Comma))
    {
        columns.push_back(parseIdentifierColumnExpr());
    }

    expect(TokenType::RightParen);

    finishStatement();

    return CreateIndexStatement{
        std::move(tableName),
        std::move(indexName),
        std::move(columns),
        unique};
}

CreateTableStatement Parser::parseCreateTableStatement()
{
    expectKeyword("CREATE");
    expectKeyword("TABLE");

    auto tableNameToken = expect(TokenType::Identifier);
    std::string tableName = std::move(tableNameToken.text);

    auto elements = parseCreateTableElements();

    finishStatement();

    return CreateTableStatement{
        std::move(tableName),
        std::move(elements.columns),
        std::move(elements.constraints)};
}

std::vector<std::unique_ptr<ConstraintExpr>> Parser::parseTableConstraints()
{
    std::vector<std::unique_ptr<ConstraintExpr>> constraints;

    while (isTableConstraintStart())
    {
        constraints.push_back(parseTableConstraint());
    }

    return constraints;
}

ParsedCreateTableElements Parser::parseCreateTableElements()
{
    ParsedCreateTableElements result;

    expect(TokenType::LeftParen);

    while (!check(TokenType::RightParen))
    {
        if (isTableConstraintStart())
        {
            result.constraints.push_back(parseTableConstraint());
        }
        else
        {
            auto parsedColumn = parseColumnDefinition();

            result.columns.push_back(std::move(parsedColumn.column));

            for (auto &constraint : parsedColumn.constraints)
            {

                result.constraints.push_back(std::move(constraint));
            }
        }

        if (!match(TokenType::Comma))
        {
            break;
        }
    }

    expect(TokenType::RightParen);

    return result;
}

ParsedColumnDefinition Parser::parseColumnDefinition()
{
    auto columnNameToken = expect(TokenType::Identifier);
    std::string columnName = std::move(columnNameToken.text);

    auto dataType = parseDataType();

    std::vector<std::unique_ptr<ConstraintExpr>> constraints;

    while (isColumnConstraintStart())
    {
        constraints.push_back(parseColumnConstraint(columnName));
    }

    auto column = std::make_unique<ColumnDefExpr>(
        std::move(columnName),
        std::move(dataType));

    return {
        std::move(column),
        std::move(constraints)};
}

std::unique_ptr<DataTypeExpr> Parser::parseDataType()
{
    Token dataTypeToken = expect(TokenType::Keyword);
    DataType type = dataTypeDefFromKeyword(dataTypeToken.text);

    std::vector<std::unique_ptr<Expr>> typeArguments;
    if (match(TokenType::LeftParen))
    {
        typeArguments.push_back(parseBigIntLiteral());

        while (match(TokenType::Comma))
        {
            typeArguments.push_back(parseBigIntLiteral());
        }

        expect(TokenType::RightParen);
        if ((type == DataType::Text) && typeArguments.size() > 1)
            throw QueryException(QueryErrorCode::Syntax, std::format("Expected 1 argument(s) for {} got: {}", dataTypeToString(type), typeArguments.size()));
        if ((type == DataType::Decimal) && typeArguments.size() > 2)
            throw QueryException(QueryErrorCode::Syntax, std::format("Expected 2 argument(s) for {} got: {}", dataTypeToString(type), typeArguments.size()));
    }

    return std::make_unique<DataTypeExpr>(
        type,
        std::move(typeArguments));
}

bool Parser::isColumnConstraintStart() const
{
    return checkKeyword("CONSTRAINT") ||
           checkKeyword("DEFAULT") ||
           checkKeyword("PRIMARY") ||
           checkKeyword("NOT") ||
           checkKeyword("UNIQUE") ||
           checkKeyword("NULL") ||
           checkKeyword("CHECK") ||
           checkKeyword("REFERENCES");
}

bool Parser::isTableConstraintStart() const
{
    return checkKeyword("CONSTRAINT") ||
           checkKeyword("PRIMARY") ||
           checkKeyword("FOREIGN") ||
           checkKeyword("UNIQUE") ||
           checkKeyword("CHECK");
}
std::optional<std::string> Parser::parseOptionalConstraintName()
{
    if (matchKeyword("CONSTRAINT"))
    {
        return parseIdentifier();
    }

    return std::nullopt;
}

std::unique_ptr<ConstraintExpr> Parser::parseColumnConstraint(const std::string &columnName)
{
    auto name = parseOptionalConstraintName();
    auto constraint = parseColumnConstraintBody(columnName);

    constraint->constraintName = std::move(name);
    return constraint;
}

std::vector<std::string> Parser::parseParenthesizedIdentifierList()
{
    expect(TokenType::LeftParen);
    std::vector<std::string> identifiers;
    identifiers.push_back(parseIdentifier());

    while (match(TokenType::Comma))
    {
        identifiers.push_back(parseIdentifier());
    }

    expect(TokenType::RightParen);
    return identifiers;
}

std::unique_ptr<ConstraintExpr> Parser::parseColumnConstraintBody(const std::string &columnName)
{
    if (matchKeyword("DEFAULT"))
    {
        return std::make_unique<DefaultConstraintExpr>(
            parseExpression(),
            columnName);
    }

    if (matchKeyword("PRIMARY"))
    {
        expectKeyword("KEY");

        return std::make_unique<PrimaryKeyConstraintExpr>(
            std::vector<std::string>{columnName});
    }

    if (matchKeyword("NOT"))
    {
        expectKeyword("NULL");

        return std::make_unique<NotNullConstraintExpr>(columnName);
    }

    if (matchKeyword("UNIQUE"))
    {
        return std::make_unique<UniqueConstraintExpr>(
            std::vector<std::string>{columnName});
    }

    if (matchKeyword("NULL"))
    {
        return std::make_unique<NullConstraintExpr>(columnName);
    }

    if (matchKeyword("CHECK"))
    {
        expect(TokenType::LeftParen);

        auto condition = parseExpression();

        expect(TokenType::RightParen);

        auto constraint = std::make_unique<CheckConstraintExpr>(
            std::move(condition));
        // constraint->columns.push_back(columnName);
        return constraint;
    }

    if (matchKeyword("REFERENCES"))
    {
        auto reference = parseReferenceClause();

        return std::make_unique<ForeignKeyConstraintExpr>(
            std::vector<std::string>{columnName},
            std::move(reference.tableName),
            std::move(reference.columns));
    }

    throw QueryException(QueryErrorCode::Syntax, "Expected column constraint, found: " + peek().text);
}

ForeignKeyReference Parser::parseReferenceClause()
{

    Token tableToken = expect(TokenType::Identifier);
    std::string tableName = std::move(tableToken.text);

    std::vector<std::string> columns;
    if (match(TokenType::LeftParen))
    {
        columns = parseIdentifierList();
        expect(TokenType::RightParen);
    }

    return ForeignKeyReference{std::move(tableName), std::move(columns)};
}

std::unique_ptr<ConstraintExpr> Parser::parseTableConstraint()
{
    auto name = parseOptionalConstraintName();
    auto constraint = parseTableConstraintBody();

    constraint->constraintName = std::move(name);
    return constraint;
}

std::unique_ptr<ConstraintExpr> Parser::parseTableConstraintBody()
{
    if (matchKeyword("PRIMARY"))
    {
        expectKeyword("KEY");

        auto columns = parseParenthesizedIdentifierList();

        return std::make_unique<PrimaryKeyConstraintExpr>(
            std::move(columns));
    }

    if (matchKeyword("UNIQUE"))
    {
        auto columns = parseParenthesizedIdentifierList();

        return std::make_unique<UniqueConstraintExpr>(
            std::move(columns));
    }

    if (matchKeyword("CHECK"))
    {
        expect(TokenType::LeftParen);

        auto condition = parseExpression();

        expect(TokenType::RightParen);

        return std::make_unique<CheckConstraintExpr>(
            std::move(condition));
    }

    if (matchKeyword("FOREIGN"))
    {
        expectKeyword("KEY");

        auto localColumns = parseParenthesizedIdentifierList();
        expectKeyword("REFERENCES");
        auto reference = parseReferenceClause();

        return std::make_unique<ForeignKeyConstraintExpr>(
            std::move(localColumns),
            std::move(reference.tableName),
            std::move(reference.columns));
    }

    throw QueryException(QueryErrorCode::Syntax, "Expected table constraint, found: " + peek().text);
}

std::vector<std::unique_ptr<Expr>> Parser::parseOptionalGroupBy()
{

    if (matchKeyword("GROUP"))
    {
        expectKeyword("BY");
        std::vector<std::unique_ptr<Expr>> items;

        items.push_back(parseExpression());

        while (match(TokenType::Comma))
        {
            items.push_back(parseExpression());
        }
        return items;
    }

    return {};
}

std::unique_ptr<Expr> Parser::parseOptionalHaving()
{
    if (matchKeyword("HAVING"))
    {
        return parseExpression();
    }

    return nullptr;
}

std::vector<std::unique_ptr<OrderByItem>> Parser::parseOptionalOrderBy()
{
    if (matchKeyword("ORDER"))
    {
        expectKeyword("BY");
        std::vector<std::unique_ptr<OrderByItem>> result{};
        auto expr = parseExpression();
        auto order{ColumnOrdering::Default};
        if (matchKeyword("DESC"))
        {
            order = ColumnOrdering::Desc;
        }
        else if (matchKeyword("ASC"))
        {
            order = ColumnOrdering::Asc;
        }

        auto nullOrder{NullOrdering::Default};
        if (matchKeyword("NULLS"))
        {
            if (matchKeyword("LAST"))
            {
                nullOrder = NullOrdering::Last;
            }
            else if (matchKeyword("FIRST"))
            {
                nullOrder = NullOrdering::First;
            }
            else
            {
                throw QueryException(QueryErrorCode::Syntax, "Expected LAST or FIRST found: " + peek().text);
            }
        }
        result.push_back(std::make_unique<OrderByItem>(OrderByItem{std::move(expr), std::move(order), std::move(nullOrder)}));
        while (match(TokenType::Comma))
        {
            auto expr = parseExpression();
            auto order{ColumnOrdering::Default};
            if (matchKeyword("DESC"))
            {
                order = ColumnOrdering::Desc;
            }
            else if (matchKeyword("ASC"))
            {
                order = ColumnOrdering::Asc;
            }

            auto nullOrder{NullOrdering::Default};
            if (matchKeyword("NULLS"))
            {
                if (matchKeyword("LAST"))
                {
                    nullOrder = NullOrdering::Last;
                }
                else if (matchKeyword("FIRST"))
                {
                    nullOrder = NullOrdering::First;
                }
                else
                {
                    throw QueryException(QueryErrorCode::Syntax, "Expected LAST or FIRST found: " + peek().text);
                }
            }
            result.push_back(std::make_unique<OrderByItem>(OrderByItem{std::move(expr), std::move(order), std::move(nullOrder)}));
        }
        return result;
    }

    return {};
}

std::unique_ptr<Expr> Parser::parseOptionalLimit()
{
    if (matchKeyword("LIMIT"))
    {
        return parseBigIntLiteral();
    }

    return nullptr;
}

std::unique_ptr<Expr> Parser::parseOptionalOffset()
{
    if (matchKeyword("OFFSET"))
    {
        return parseBigIntLiteral();
    }

    return nullptr;
}

std::unique_ptr<Expr> Parser::parseBigIntLiteral()
{
    const auto token = expect(TokenType::Number);

    std::int64_t value{};
    const auto *begin = token.text.data();
    const auto *end = begin + token.text.size();
    const auto parsed = std::from_chars(begin, end, value);

    if (parsed.ec == std::errc::result_out_of_range)
    {
        throw QueryNumericOverflow(
            "BIGINT literal is out of range: " + token.text);
    }

    if (parsed.ec != std::errc{} || parsed.ptr != end)
    {
        throw QueryException(
            QueryErrorCode::Syntax,
            "Expected a BIGINT literal");
    }

    return std::make_unique<NumberExpr>(NumberValue{value});
}

SelectStatement Parser::parseSelectStatement()
{
    auto select = parseSelectBody();
    finishStatement();
    return select;
}

SelectStatement Parser::parseSubquery()
{
    expect(TokenType::LeftParen);
    auto select = parseSelectBody();
    expect(TokenType::RightParen);
    return select;
}

SelectStatement Parser::parseSelectBody()
{
    expectKeyword("SELECT");
    bool distinct{false};
    if (matchKeyword("DISTINCT"))
    {
        distinct = true;
    }
    auto selectList = parseSelectList();
    auto from = parseOptionalFrom();
    auto where = parseOptionalWhere();
    auto groupBy = parseOptionalGroupBy();
    auto having = parseOptionalHaving();
    auto orderBy = parseOptionalOrderBy();
    auto limit = parseOptionalLimit();
    auto offset = parseOptionalOffset();

    return SelectStatement{
        std::move(distinct),
        std::move(selectList),
        std::make_unique<TableRef>(std::move(from)),
        std::move(where),
        std::move(groupBy),
        std::move(having),
        std::move(orderBy),
        std::move(limit),
        std::move(offset)

    };
}

DeleteStatement Parser::parseDeleteStatement()
{
    expectKeyword("DELETE");

    auto from = parseRequiredFrom();
    auto where = parseOptionalWhere();
    finishStatement();

    return DeleteStatement{
        std::make_unique<TableRef>(std::move(from)),
        std::move(where)};
}

InsertStatement Parser::parseInsertStatement()
{
    expectKeyword("INSERT");
    expectKeyword("INTO");

    Token table = expect(TokenType::Identifier);
    std::string tableName = std::move(table.text);
    std::vector<std::string> columns;

    if (match(TokenType::LeftParen))
    {
        columns = parseIdentifierList();
        expect(TokenType::RightParen);
    }
    std::vector<std::vector<std::unique_ptr<Expr>>> valuesList;
    expectKeyword("VALUES");

    while (match(TokenType::LeftParen))
    {
        // expect(TokenType::LeftParen);
        // std::vector<std::unique_ptr<Expr>> values;

        auto values = parseExpressionList(columns.size());
        valuesList.push_back(std::move(values));
        expect(TokenType::RightParen);
        if (!match(TokenType::Comma))
        {
            break;
        }
    }

    finishStatement();

    return InsertStatement{
        std::move(tableName),
        std::move(columns),
        std::move(valuesList)};
}

UpdateStatement Parser::parseUpdateStatement()
{
    expectKeyword("UPDATE");

    Token table = expect(TokenType::Identifier);
    std::string tableName = std::move(table.text);

    expectKeyword("SET");
    std::vector<Assignment> assignments;
    assignments.push_back(parseAssignment());
    while (match(TokenType::Comma))
    {
        assignments.push_back(parseAssignment());
    }

    auto where = parseOptionalWhere();
    finishStatement();

    return UpdateStatement{
        std::move(tableName),
        std::move(assignments),
        std::move(where)};
}

const Token &Parser::peek() const
{
    return tokens[pos];
}

const Token &Parser::previous() const
{
    return tokens[pos - 1];
}

bool Parser::isAtEnd() const
{
    return peek().type == TokenType::End;
}

const Token &Parser::advance()
{
    if (!isAtEnd())
    {
        pos++;
    }

    return previous();
}

bool Parser::check(TokenType type) const
{
    return peek().type == type;
}

bool Parser::checkKeyword(const std::string &keyword, std::size_t lookahead) const
{
    if (lookahead >= tokens.size() - pos)
        return false;
    const Token &token = tokens[pos + lookahead];
    return token.type == TokenType::Keyword && token.text == keyword;
}

bool Parser::match(TokenType type)
{
    if (check(type))
    {
        advance();
        return true;
    }

    return false;
}

bool Parser::matchKeyword(const std::string &keyword)
{
    if (checkKeyword(keyword))
    {
        advance();
        return true;
    }

    return false;
}

bool Parser::checkOperator(const std::string &op) const
{
    return peek().type == TokenType::Operator && peek().text == op;
}

bool Parser::matchOperator(const std::string &op)
{
    if (checkOperator(op))
    {
        advance();
        return true;
    }

    return false;
}

bool Parser::matchStar()
{
    if (match(TokenType::Star))
    {
        return true;
    }

    return matchOperator("*");
}

Token Parser::expect(TokenType type)
{
    if (!check(type))
    {
        throw QueryException(QueryErrorCode::Syntax, "Unexpected token: " + peek().text);
    }

    return advance();
}

void Parser::expectKeyword(const std::string &keyword)
{
    if (!matchKeyword(keyword))
    {
        throw QueryException(QueryErrorCode::Syntax, "Expected keyword: " + keyword);
    }
}

void Parser::expectOperator(const std::string &op)
{
    if (!matchOperator(op))
    {
        throw QueryException(QueryErrorCode::Syntax, "Expected operator: " + op);
    }
}

void Parser::finishStatement()
{
    match(TokenType::Semicolon);
    expect(TokenType::End);
}

std::unique_ptr<Expr> Parser::parseOptionalWhere()
{
    if (matchKeyword("WHERE"))
    {

        return parseExpression();
    }

    return nullptr;
}

std::string Parser::parseIdentifier()
{

    Token name = expect(TokenType::Identifier);
    return std::string{std::move(name.text)};
}

std::unique_ptr<Expr> Parser::parseIdentifierExpr()
{
    Token name = expect(TokenType::Identifier);
    if (match(TokenType::LeftParen))
    {
        auto distinct{false};
        if (matchKeyword("DISTINCT"))
        {
            distinct = true;
        }
        if (matchStar())
        {
            expect(TokenType::RightParen);
            return std::make_unique<FunctionCallExpr>(
                std::move(name.text),
                std::vector<std::unique_ptr<Expr>>{},
                true,
                distinct);
        }
        std::vector<std::unique_ptr<Expr>> args;
        while (!match(TokenType::RightParen))
        {
            args.push_back(parseExpression());
            match(TokenType::Comma);
        }

        return std::make_unique<FunctionCallExpr>(std::move(name.text), std::move(args), false, distinct);
    }
    std::vector<std::string> parts;
    parts.push_back(std::move(name.text));
    while (match(TokenType::Dot))
    {
        parts.push_back(expect(TokenType::Identifier).text);
    }
    return std::make_unique<ColumnExpr>(std::move(parts));
}

std::unique_ptr<ColumnExpr> Parser::parseIdentifierColumnExpr()
{
    Token name = expect(TokenType::Identifier);

    std::vector<std::string> parts;
    parts.push_back(std::move(name.text));

    while (match(TokenType::Dot))
    {
        name = expect(TokenType::Identifier);
        parts.push_back(std::move(name.text));
    }

    return std::make_unique<ColumnExpr>(std::move(parts));
}

std::vector<std::string> Parser::parseIdentifierList()
{
    std::vector<std::string> identifiers;

    Token name = expect(TokenType::Identifier);
    identifiers.push_back(std::move(name.text));

    while (match(TokenType::Comma))
    {
        name = expect(TokenType::Identifier);
        identifiers.push_back(std::move(name.text));
    }

    return identifiers;
}

std::vector<std::unique_ptr<Expr>> Parser::parseExpressionList(std::size_t maxCount)
{
    std::vector<std::unique_ptr<Expr>> expressions;
    expressions.reserve(maxCount);

    expressions.push_back(parseExpression());

    while (match(TokenType::Comma))
    {
        expressions.push_back(parseExpression());
    }

    return expressions;
}

Assignment Parser::parseAssignment()
{
    auto target = parseIdentifierColumnExpr();
    expectOperator("=");
    auto value = parseExpression();

    return Assignment(std::move(target), std::move(value));
}

std::unique_ptr<SelectItem> Parser::parseSelectItem()
{
    if (matchStar())
    {
        return std::make_unique<WildcardSelectItem>();
    }

    if (check(TokenType::Identifier))
    {
        std::size_t savedPos = pos;

        std::vector<std::string> parts;
        Token name = expect(TokenType::Identifier);
        parts.push_back(std::move(name.text));

        while (match(TokenType::Dot))
        {
            if (matchStar())
            {
                return std::make_unique<QualifiedWildcardSelectItem>(
                    std::move(parts));
            }

            name = expect(TokenType::Identifier);
            parts.push_back(std::move(name.text));
        }

        pos = savedPos;
    }

    auto expr = parseExpression();
    std::string alias;
    if (matchKeyword("AS"))
    {
        alias = expect(TokenType::Identifier).text;
    }

    return std::make_unique<ExprSelectItem>(
        std::move(expr),
        std::move(alias));
}

std::vector<std::unique_ptr<SelectItem>> Parser::parseSelectList()
{
    std::vector<std::unique_ptr<SelectItem>> items;

    items.push_back(parseSelectItem());

    while (match(TokenType::Comma))
    {
        items.push_back(parseSelectItem());
    }

    return items;
}

JoinType Parser::parseJoinType()
{
    if (matchKeyword("JOIN"))
    {
        return JoinType::Inner;
    }

    if (matchKeyword("INNER"))
    {
        expectKeyword("JOIN");
        return JoinType::Inner;
    }

    if (matchKeyword("LEFT"))
    {
        matchKeyword("OUTER");
        expectKeyword("JOIN");
        return JoinType::LeftOuter;
    }

    if (matchKeyword("RIGHT"))
    {
        matchKeyword("OUTER");
        expectKeyword("JOIN");
        return JoinType::RightOuter;
    }

    if (matchKeyword("FULL"))
    {
        matchKeyword("OUTER");
        expectKeyword("JOIN");
        return JoinType::FullOuter;
    }

    if (matchKeyword("CROSS"))
    {
        expectKeyword("JOIN");
        return JoinType::Cross;
    }

    throw QueryException(QueryErrorCode::Syntax, "Expected join type");
}

TableRef Parser::parseOptionalFrom()
{
    if (!matchKeyword("FROM"))
    {
        return TableRef{.value = EmptyTableRef{}};
    }

    return parseTableRef();
}

TableRef Parser::parseRequiredFrom()
{
    expectKeyword("FROM");
    return parseTableRef();
}

TableRef Parser::parseTableFactor()
{
    if (check(TokenType::LeftParen))
    {
        auto query = parseSubquery();
        expectKeyword("AS");
        return TableRef{.value = DerivedTableRef{std::move(query), expect(TokenType::Identifier).text}};
    }
    Token name = expect(TokenType::Identifier);
    if (matchKeyword("AS"))
    {
        Token alias = expect(TokenType::Identifier);
        return TableRef{.value = NamedTableRef{name.text, alias.text}};
    }
    return TableRef{.value = NamedTableRef{name.text, std::nullopt}};
}

TableRef Parser::parseTableRef()
{
    auto left = parseTableFactor();

    while (checkKeyword("JOIN") ||
           checkKeyword("INNER") ||
           checkKeyword("LEFT") ||
           checkKeyword("RIGHT") ||
           checkKeyword("FULL") ||
           checkKeyword("CROSS"))
    {
        JoinType type = parseJoinType();
        auto right = parseTableFactor();

        std::unique_ptr<Expr> condition;
        if (type != JoinType::Cross)
        {
            expectKeyword("ON");
            condition = parseExpression();
        }

        left = TableRef{.value = JoinTableRef{
                            std::make_unique<TableRef>(std::move(left)),
                            std::make_unique<TableRef>(std::move(right)),
                            type,
                            std::move(condition)}};
    }

    return left;
}

bool Parser::isComparisonOperator(const Token &token)
{
    if (token.type != TokenType::Operator)
    {
        return false;
    }

    return token.text == "=" ||
           token.text == "<>" ||
           token.text == "<" ||
           token.text == "<=" ||
           token.text == ">" ||
           token.text == ">=";
}

bool Parser::isArithmeticOperator(const Token &token)
{
    if (token.type != TokenType::Operator)
    {
        return false;
    }

    return token.text == "+" ||
           token.text == "-" ||
           token.text == "*" ||
           token.text == "/";
}

bool Parser::isBinaryOperator(const Token &token)
{
    if (token.type != TokenType::Operator)
    {
        return false;
    }

    return token.text == "AND" ||
           token.text == "OR" ||
           isComparisonOperator(token) ||
           isArithmeticOperator(token);
}

bool Parser::isUnaryOperator(const Token &token)
{
    if (token.type != TokenType::Operator)
    {
        return false;
    }

    return token.text == "NOT" ||
           token.text == "-" ||
           token.text == "+";
}

// parseExpression()
// -> parseLogicalOr()
// -> parseLogicalAnd()
// -> parseComparison()
// -> parseAdditive()
// -> parseMultiplicative()
// -> parseUnary()
// -> parsePrimary()

BinaryOperator Parser::binaryOpFromToken(const Token &token)
{
    if (token.type != TokenType::Operator)
    {
        throw std::runtime_error("Incorrect token type was passed");
    }
    if (token.text == "AND")
    {
        return BinaryOperator::And;
    }
    if (token.text == "OR")
    {
        return BinaryOperator::Or;
    }
    if (token.text == "+")
    {
        return BinaryOperator::Add;
    }
    if (token.text == "-")
    {
        return BinaryOperator::Subtract;
    }
    if (token.text == "*")
    {
        return BinaryOperator::Multiply;
    }
    if (token.text == "/")
    {
        return BinaryOperator::Divide;
    }

    if (token.text == "=")
    {
        return BinaryOperator::Eq;
    }
    if (token.text == ">=")
    {
        return BinaryOperator::Ge;
    }
    if (token.text == ">")
    {
        return BinaryOperator::Gt;
    }
    if (token.text == "<=")
    {
        return BinaryOperator::Le;
    }
    if (token.text == "<")
    {
        return BinaryOperator::Lt;
    }
    if (token.text == "<>")
    {
        return BinaryOperator::Ne;
    }
    throw QueryException(QueryErrorCode::Syntax, "Unknown binary operator token");
}

BinaryOperator Parser::parseBinaryOp()
{
    Token token = expect(TokenType::Operator);
    return binaryOpFromToken(token);
}

UnaryOperator Parser::unaryOpFromToken(const Token &token)
{
    if (token.type != TokenType::Operator)
    {
        throw std::runtime_error("Incorrect token type was passed");
    }
    if (token.text == "-")
    {
        return UnaryOperator::Negate;
    }
    if (token.text == "+")
    {
        return UnaryOperator::Positive;
    }
    if (token.text == "NOT")
    {
        return UnaryOperator::Not;
    }
    throw QueryException(QueryErrorCode::Syntax, "Unknown unary operator token");
}

UnaryOperator Parser::parseUnaryOp()
{
    Token token = expect(TokenType::Operator);
    return unaryOpFromToken(token);
}

std::unique_ptr<Expr> Parser::parsePrimary()
{
    if (matchKeyword("EXISTS"))
    {
        return std::make_unique<ExistsSubqueryExpr>(parseSubquery());
    }
    if (check(TokenType::LeftParen) && checkKeyword("SELECT", 1))
    {
        return std::make_unique<ScalarSubqueryExpr>(parseSubquery());
    }
    if (match(TokenType::LeftParen))
    {
        auto expr = parseExpression();
        expect(TokenType::RightParen);
        return expr;
    }
    if (check(TokenType::Identifier))
    {
        return parseIdentifierExpr();
    }

    if (check(TokenType::Number))
    {
        const std::string text = advance().text;

        if (text.find('.') != std::string::npos)
        {
            return std::make_unique<NumberExpr>(
                NumberValue{DecimalLiteral{.text = text}});
        }

        std::int64_t value{};
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        if (parsed.ec == std::errc::result_out_of_range)
        {
            throw QueryNumericOverflow("Integer literal is out of range: " + text);
        }
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
        {
            throw QueryException(QueryErrorCode::Syntax, "Invalid integer literal: " + text);
        }
        if (value >= std::numeric_limits<std::int32_t>::min() &&
            value <= std::numeric_limits<std::int32_t>::max())
        {
            return std::make_unique<NumberExpr>(
                NumberValue{static_cast<std::int32_t>(value)});
        }

        return std::make_unique<NumberExpr>(NumberValue{value});
    }

    if (matchKeyword("DATE"))
    {
        const auto token = expect(TokenType::String);
        return std::make_unique<DateExpr>(DateValue{dateToDays(token.text)});
    }

    if (matchKeyword("DATETIME"))
    {
        const auto token = expect(TokenType::String);
        const auto [msSinceEpoch, offset] = dateTimeOffsetToMilliseconds(token.text);
        return std::make_unique<DateTimeOffsetExpr>(DateTimeOffsetValue{.msSinceEpoch = msSinceEpoch, .minutesOffset = offset});
    }

    if (matchKeyword("DATETIMEOFFSET"))
    {
        const auto token = expect(TokenType::String);
        const auto [msSinceEpoch, offset] = dateTimeOffsetToMilliseconds(token.text);
        return std::make_unique<DateTimeOffsetExpr>(DateTimeOffsetValue{.msSinceEpoch = msSinceEpoch, .minutesOffset = offset});
    }

    if (check(TokenType::String))
    {
        std::string value = advance().text;
        return std::make_unique<StringExpr>(std::move(value));
    }
    if (matchKeyword("TRUE"))
    {
        return std::make_unique<BooleanExpr>(true);
    }

    if (matchKeyword("FALSE"))
    {
        return std::make_unique<BooleanExpr>(false);
    }

    if (matchKeyword("NULL"))
    {
        return std::make_unique<NullExpr>();
    }

    throw QueryException(QueryErrorCode::Syntax, "Expected expression, got: " + peek().text);
}

std::unique_ptr<Expr> Parser::parseExpression()
{

    return parseOr();
}

std::unique_ptr<Expr> Parser::parseOr()
{
    auto left = parseAnd();

    while (matchKeyword("OR"))
    {
        auto right = parseAnd();
        left = std::make_unique<BinaryExpr>(
            BinaryOperator::Or,
            std::move(left),
            std::move(right));
    }

    return left;
}

std::unique_ptr<Expr> Parser::parseAnd()
{
    auto left = parseNot();

    while (matchKeyword("AND"))
    {
        auto right = parseNot();
        left = std::make_unique<BinaryExpr>(
            BinaryOperator::And,
            std::move(left),
            std::move(right));
    }

    return left;
}

std::unique_ptr<Expr> Parser::parseNot()
{
    if (matchKeyword("NOT"))
    {
        auto operand = parseNot();
        return std::make_unique<UnaryExpr>(
            UnaryOperator::Not,
            std::move(operand));
    }

    return parseComparison();
}

std::unique_ptr<Expr> Parser::parseComparison()
{
    auto left = parseAdditive();

    while (true)
    {
        if (isComparisonOperator(peek()))
        {
            BinaryOperator op = parseBinaryOp();
            auto right = parseAdditive();

            left = std::make_unique<BinaryExpr>(
                op,
                std::move(left),
                std::move(right));
            continue;
        }

        if (matchKeyword("IN"))
        {
            left = std::make_unique<InSubqueryExpr>(std::move(left), parseSubquery());
            continue;
        }

        if (matchKeyword("IS"))
        {
            bool negated = matchKeyword("NOT");
            expectKeyword("NULL");

            left = std::make_unique<IsNullExpr>(
                std::move(left),
                negated);
            continue;
        }

        break;
    }

    return left;
}

std::unique_ptr<Expr> Parser::parseAdditive()
{
    auto left = parseMultiplicative();

    while (isArithmeticOperator(peek()) && (peek().text == "+" || peek().text == "-"))
    {
        BinaryOperator op = parseBinaryOp();
        auto right = parseMultiplicative();

        left = std::make_unique<BinaryExpr>(
            op,
            std::move(left),
            std::move(right));
    }

    return left;
}

std::unique_ptr<Expr> Parser::parseMultiplicative()
{
    auto left = parseArithmeticUnary();

    while (isArithmeticOperator(peek()) && (peek().text == "*" || peek().text == "/"))
    {
        BinaryOperator op = parseBinaryOp();
        auto right = parseArithmeticUnary();

        left = std::make_unique<BinaryExpr>(
            op,
            std::move(left),
            std::move(right));
    }

    return left;
}

std::unique_ptr<Expr> Parser::parseArithmeticUnary()
{
    if (isUnaryOperator(peek()))
    {
        UnaryOperator op = parseUnaryOp();
        auto operand = parseArithmeticUnary();

        return std::make_unique<UnaryExpr>(
            op,
            std::move(operand));
    }

    return parsePrimary();
}
