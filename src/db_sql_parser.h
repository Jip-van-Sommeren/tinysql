#pragma once

#include "db_sql_lexer.h"
#include "db_types.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

enum class ExprKind : std::uint8_t
{
    Literal,
    FunctionCall,
    ColumnReference,
    Binary,
    Unary,
    IsNull,
    DataType,
    ColumnDefinition,
    ScalarSubquery,
    InSubquery,
    ExistsSubquery
};

struct Expr
{
    explicit Expr(ExprKind kind)
        : kind_(kind)
    {
    }

    virtual ~Expr() = default;

    ExprKind kind() const noexcept
    {
        return kind_;
    }

private:
    ExprKind kind_;
};

struct ColumnExpr : Expr
{
    std::vector<std::string> parts;

    explicit ColumnExpr(std::vector<std::string> parts);
};

struct NumberExpr : Expr
{
    NumberValue value;

    explicit NumberExpr(NumberValue value);
};

struct StringExpr : Expr
{
    std::string value;

    explicit StringExpr(std::string value);
};

struct DateExpr : Expr
{
    DateValue value;

    explicit DateExpr(DateValue value);
};

struct DateTimeOffsetExpr : Expr
{
    DateTimeOffsetValue value;

    explicit DateTimeOffsetExpr(DateTimeOffsetValue value);
};

struct FunctionCallExpr : Expr
{
    std::string name;
    std::vector<std::unique_ptr<Expr>> arguments;
    bool starArgument{false}; // Indicates if the function call has a star argument (e.g., COUNT(*))
    bool distinct{false};     // Indicates if the function call has a DISTINCT modifier (e.g., COUNT(DISTINCT column))

    explicit FunctionCallExpr(
        std::string name,
        std::vector<std::unique_ptr<Expr>> arguments,
        bool starArgument = false,
        bool distinct = false);
};

struct BooleanExpr : Expr
{
    bool value;

    explicit BooleanExpr(bool value)
        : Expr(ExprKind::Literal),
          value(value)
    {
    }
};

struct NullExpr : Expr
{
    NullExpr()
        : Expr(ExprKind::Literal)
    {
    }
};

enum class LogicalOp
{
    And,
    Or
};

enum class ComparisonOp
{
    Gt,
    Ge,
    Lt,
    Le,
    Eq,
    Ne
};

enum class ArithmeticOp
{
    Add,
    Subtract,
    Multiply,
    Divide
};

struct UnaryExpr : Expr
{
    UnaryOperator op;
    std::unique_ptr<Expr> operand;

    UnaryExpr(
        UnaryOperator op,
        std::unique_ptr<Expr> operand);
};

struct BinaryExpr : Expr
{
    BinaryOperator op;
    std::unique_ptr<Expr> left;
    std::unique_ptr<Expr> right;

    BinaryExpr(
        BinaryOperator op,
        std::unique_ptr<Expr> left,
        std::unique_ptr<Expr> right);
};

struct IsNullExpr : Expr
{
    std::unique_ptr<Expr> operand;
    bool negated; // false = IS NULL, true = IS NOT NULL

    IsNullExpr(std::unique_ptr<Expr> operand, bool negated)
        : Expr(ExprKind::IsNull),
          operand(std::move(operand)),
          negated(negated)
    {
    }
};

struct ConstraintExpr
{
    ConstraintType constraintType;
    std::optional<std::string> constraintName;

    explicit ConstraintExpr(ConstraintType type)
        : constraintType(type),
          kind_(type)
    {
    }

    virtual ~ConstraintExpr() = default;

    ConstraintType kind() const noexcept
    {
        return kind_;
    }

private:
    ConstraintType kind_;
};

struct PrimaryKeyConstraintExpr : ConstraintExpr
{
    std::vector<std::string> columns;

    explicit PrimaryKeyConstraintExpr(std::vector<std::string> columns)
        : ConstraintExpr(ConstraintType::PrimaryKey),
          columns(std::move(columns))
    {
    }
};

struct UniqueConstraintExpr : ConstraintExpr
{
    std::vector<std::string> columns;

    explicit UniqueConstraintExpr(std::vector<std::string> columns)
        : ConstraintExpr(ConstraintType::Unique),
          columns(std::move(columns))
    {
    }
};

struct CheckConstraintExpr : ConstraintExpr
{
    std::unique_ptr<Expr> condition;

    explicit CheckConstraintExpr(std::unique_ptr<Expr> condition)
        : ConstraintExpr(ConstraintType::Check),
          condition(std::move(condition))
    {
    }
};

struct DefaultConstraintExpr : ConstraintExpr
{
    std::unique_ptr<Expr> value;
    std::string columnName;

    explicit DefaultConstraintExpr(std::unique_ptr<Expr> value, std::string columnName)
        : ConstraintExpr(ConstraintType::Default),
          value(std::move(value)), columnName(std::move(columnName))
    {
    }
};

struct NotNullConstraintExpr : ConstraintExpr
{
    std::string columnName;

    explicit NotNullConstraintExpr(std::string columnName)
        : ConstraintExpr(ConstraintType::NotNull),
          columnName(std::move(columnName))
    {
    }
};

struct NullConstraintExpr : ConstraintExpr
{
    std::string columnName;

    explicit NullConstraintExpr(std::string columnName)
        : ConstraintExpr(ConstraintType::Null),
          columnName(std::move(columnName))
    {
    }
};

struct ForeignKeyConstraintExpr : ConstraintExpr
{
    std::vector<std::string> localColumns;
    std::string referencedTable;
    std::vector<std::string> referencedColumns;

    ForeignKeyConstraintExpr(
        std::vector<std::string> localColumns,
        std::string referencedTable,
        std::vector<std::string> referencedColumns)
        : ConstraintExpr(ConstraintType::ForeignKey),
          localColumns(std::move(localColumns)),
          referencedTable(std::move(referencedTable)),
          referencedColumns(std::move(referencedColumns))
    {
    }
};

struct DataTypeExpr : Expr
{
    DataType type;
    std::vector<std::unique_ptr<Expr>> typeArguments;

    explicit DataTypeExpr(
        DataType type,
        std::vector<std::unique_ptr<Expr>> typeArguments = {});
};

struct ColumnDefExpr : Expr
{
    std::string columnName;
    std::unique_ptr<DataTypeExpr> dataType;

    ColumnDefExpr(
        std::string columnName,
        std::unique_ptr<DataTypeExpr> dataType);
};

struct SelectItem
{
    virtual ~SelectItem() = default;
};

struct WildcardSelectItem : SelectItem
{
};

struct QualifiedWildcardSelectItem : SelectItem
{
    std::vector<std::string> qualifierParts;

    explicit QualifiedWildcardSelectItem(std::vector<std::string> qualifierParts);
};

struct ExprSelectItem : SelectItem
{
    std::unique_ptr<Expr> expr;
    std::string alias;

    explicit ExprSelectItem(
        std::unique_ptr<Expr> expr,
        std::string alias = {});
};

struct ForeignKeyReference
{
    std::string tableName;
    std::vector<std::string> columns;
    explicit ForeignKeyReference(std::string tableName, std::vector<std::string> columns)
        : tableName(std::move(tableName)),
          columns(std::move(columns))
    {
    }
};

enum class NullOrdering
{
    Default,
    First,
    Last
};

enum class ColumnOrdering
{
    Default,
    Asc,
    Desc
};

struct OrderByItem
{
    std::unique_ptr<Expr> expr;
    ColumnOrdering colOrdering;
    NullOrdering nullOrdering;

    OrderByItem(
        std::unique_ptr<Expr> expr, ColumnOrdering colOrdering, NullOrdering nullOrdering);
};

enum class JoinType
{
    Inner,
    LeftOuter,
    RightOuter,
    FullOuter,
    Cross
};

struct TableRef;

struct EmptyTableRef
{
};

struct NamedTableRef
{
    std::string name;
    std::optional<std::string> alias;

    explicit NamedTableRef(std::string name, std::optional<std::string> alias);
};

struct JoinTableRef
{
    std::unique_ptr<TableRef> left;
    std::unique_ptr<TableRef> right;
    JoinType type;
    std::unique_ptr<Expr> condition;

    JoinTableRef(
        std::unique_ptr<TableRef> left,
        std::unique_ptr<TableRef> right,
        JoinType type,
        std::unique_ptr<Expr> condition);
};
struct SelectStatement
{
    bool distinct{false};
    std::vector<std::unique_ptr<SelectItem>> selectList;
    std::unique_ptr<TableRef> from;
    std::unique_ptr<Expr> where;
    std::vector<std::unique_ptr<Expr>> groupBy;
    std::unique_ptr<Expr> having;
    std::vector<std::unique_ptr<OrderByItem>> orderBy;
    std::unique_ptr<Expr> limit;
    std::unique_ptr<Expr> offset;

    SelectStatement(
        bool distinct,
        std::vector<std::unique_ptr<SelectItem>> selectList,
        std::unique_ptr<TableRef> from,
        std::unique_ptr<Expr> where,
        std::vector<std::unique_ptr<Expr>> groupBy,
        std::unique_ptr<Expr> having,
        std::vector<std::unique_ptr<OrderByItem>> orderBy,
        std::unique_ptr<Expr> limit,
        std::unique_ptr<Expr> offset

    );
};

struct DerivedTableRef
{
    SelectStatement query;
    std::string alias;
};

struct TableRef
{
    std::variant<NamedTableRef, JoinTableRef, EmptyTableRef, DerivedTableRef> value;
};

struct ScalarSubqueryExpr : Expr
{
    SelectStatement query;
    explicit ScalarSubqueryExpr(SelectStatement query)
        : Expr(ExprKind::ScalarSubquery),
          query(std::move(query))
    {
    }
};

struct InSubqueryExpr : Expr
{
    SelectStatement query;
    std::unique_ptr<Expr> operand;

    InSubqueryExpr(std::unique_ptr<Expr> operand, SelectStatement query)
        : Expr(ExprKind::InSubquery),
          query(std::move(query)), operand(std::move(operand))
    {
    }
};

struct ExistsSubqueryExpr : Expr
{
    SelectStatement query;
    explicit ExistsSubqueryExpr(SelectStatement query)
        : Expr(ExprKind::ExistsSubquery),
          query(std::move(query))
    {
    }
};

struct DeleteStatement
{
    std::unique_ptr<TableRef> from;
    std::unique_ptr<Expr> where;

    DeleteStatement(
        std::unique_ptr<TableRef> from,
        std::unique_ptr<Expr> where);
};

struct CreateTableStatement
{
    std::string tableName;
    std::vector<std::unique_ptr<ColumnDefExpr>> columns;      // column name and data type
    std::vector<std::unique_ptr<ConstraintExpr>> constraints; // foreign key references, etc. column level constraint in columndefexpr

    CreateTableStatement(
        std::string tableName,
        std::vector<std::unique_ptr<ColumnDefExpr>> columns,
        std::vector<std::unique_ptr<ConstraintExpr>> constraints);
};

struct InsertStatement
{
    std::string tableName;
    std::vector<std::string> columns;
    std::vector<std::vector<std::unique_ptr<Expr>>> valuesList;

    InsertStatement(
        std::string tableName,
        std::vector<std::string> columns,
        std::vector<std::vector<std::unique_ptr<Expr>>> valuesList);
};

struct Assignment
{
    std::unique_ptr<ColumnExpr> target;
    std::unique_ptr<Expr> value;

    Assignment(
        std::unique_ptr<ColumnExpr> target,
        std::unique_ptr<Expr> value);
};

struct UpdateStatement
{
    std::string tableName;
    std::vector<Assignment> assignments;
    std::unique_ptr<Expr> where;

    UpdateStatement(
        std::string tableName,
        std::vector<Assignment> assignments,
        std::unique_ptr<Expr> where);
};

struct ParsedCreateTableElements
{
    std::vector<std::unique_ptr<ColumnDefExpr>> columns;
    std::vector<std::unique_ptr<ConstraintExpr>> constraints;
};

struct ParsedColumnDefinition
{
    std::unique_ptr<ColumnDefExpr> column;
    std::vector<std::unique_ptr<ConstraintExpr>> constraints;
};

struct CreateIndexStatement
{
    std::string tableName;
    std::string name;
    std::vector<std::unique_ptr<ColumnExpr>> columns;
    bool unique;

    CreateIndexStatement(std::string tableName,
                         std::string name,
                         std::vector<std::unique_ptr<ColumnExpr>> columns,
                         bool unique)
        : tableName(std::move(tableName)),
          name(std::move(name)),
          columns(std::move(columns)),
          unique(unique) {};
};

struct DropTableStatement
{
    std::vector<std::string> tableNames;
    bool cascade;
    DropTableStatement(std::vector<std::string> tableNames, bool cascade)
        : tableNames(std::move(tableNames)), cascade(cascade) {}
};

struct DropIndexStatement
{
    std::string indexName;
    explicit DropIndexStatement(std::string indexName) : indexName(std::move(indexName)) {}
};

struct TruncateTableStatement
{
    std::vector<std::string> tableNames;
    bool cascade;
    TruncateTableStatement(std::vector<std::string> tableNames, bool cascade)
        : tableNames(std::move(tableNames)), cascade(cascade) {}
};

struct RenameTableAction
{
    std::string oldName;
    std::string newName;
};
struct RenameColumnAction
{
    std::string oldName;
    std::string newName;
};
struct AddColumnAction
{
    ParsedColumnDefinition columnDef;
};
struct AddConstraintAction
{
    std::unique_ptr<ConstraintExpr> constraint;
};
struct DropColumnAction
{
    std::string columnName;
    bool cascade = false;
};
struct DropConstraintAction
{
    std::string constraintName;
};

using AlterTableAction = std::variant<
    RenameTableAction,
    RenameColumnAction,
    AddColumnAction,
    AddConstraintAction,
    DropColumnAction,
    DropConstraintAction>;

struct AlterTableStatement
{
    std::string tableName;
    AlterTableAction action;
};

using Statement = std::variant<
    InsertStatement,
    SelectStatement,
    DeleteStatement,
    CreateTableStatement,
    UpdateStatement,
    CreateIndexStatement,
    DropTableStatement,
    DropIndexStatement,
    TruncateTableStatement,
    AlterTableStatement

    >;

class Parser
{
public:
    explicit Parser(std::vector<Token> tokens);

    Statement parseStatement();
    SelectStatement parseSelectStatement();
    DeleteStatement parseDeleteStatement();
    InsertStatement parseInsertStatement();
    UpdateStatement parseUpdateStatement();
    CreateTableStatement parseCreateTableStatement();
    CreateIndexStatement parseCreateIndexStatement(bool unique);

    AlterTableStatement parseAlterTableStatement();

    DropTableStatement parseDropTableStatement();

    DropIndexStatement parseDropIndexStatement();

    TruncateTableStatement parseTruncateTableStatement();

    static std::int32_t dateToDays(const std::string &text);
    static std::int64_t dateTimeToMilliseconds(const std::string &text);

    static std::pair<std::int64_t, std::int32_t> dateTimeOffsetToMilliseconds(const std::string &text);

private:
    std::vector<Token> tokens;
    std::size_t pos;

    const Token &peek() const;
    const Token &previous() const;
    bool isAtEnd() const;
    const Token &advance();
    bool check(TokenType type) const;
    bool checkKeyword(const std::string &keyword, std::size_t lookahead = 0) const;
    bool match(TokenType type);
    bool matchKeyword(const std::string &keyword);
    bool checkOperator(const std::string &op) const;
    bool matchOperator(const std::string &op);
    bool matchStar();
    Token expect(TokenType type);
    void expectKeyword(const std::string &keyword);
    void expectOperator(const std::string &op);
    void finishStatement();
    std::unique_ptr<Expr> parseOptionalWhere();
    std::unique_ptr<Expr> parseIdentifierParts();

    std::unique_ptr<Expr> parseIdentifierExpr();
    std::unique_ptr<ColumnExpr> parseIdentifierColumnExpr();
    std::vector<std::string> parseIdentifierList();
    std::vector<std::unique_ptr<Expr>> parseExpressionList(std::size_t maxCount = std::numeric_limits<std::uint32_t>::max());
    Assignment parseAssignment();
    std::unique_ptr<SelectItem> parseSelectItem();
    std::vector<std::unique_ptr<SelectItem>> parseSelectList();
    JoinType parseJoinType();
    TableRef parseOptionalFrom();
    TableRef parseRequiredFrom();
    SelectStatement parseSelectBody();
    SelectStatement parseSubquery();
    TableRef parseTableFactor();
    TableRef parseTableRef();

    std::unique_ptr<Expr> parseOptionalHaving();
    std::vector<std::unique_ptr<Expr>> parseOptionalGroupBy();
    bool isComparisonOperator(const Token &token);
    bool isArithmeticOperator(const Token &token);
    bool isBinaryOperator(const Token &token);
    bool isUnaryOperator(const Token &token);

    BinaryOperator binaryOpFromToken(const Token &token);
    BinaryOperator parseBinaryOp();

    UnaryOperator unaryOpFromToken(const Token &token);
    UnaryOperator parseUnaryOp();

    std::unique_ptr<Expr> parseExpression();
    std::unique_ptr<Expr> parseOr();
    std::unique_ptr<Expr> parseAnd();

    std::unique_ptr<Expr> parseNot();

    std::unique_ptr<Expr> parseAdditive();
    std::unique_ptr<Expr> parseMultiplicative();
    std::unique_ptr<Expr> parseComparison();
    std::unique_ptr<Expr> parseArithmeticUnary();

    std::unique_ptr<Expr> parseOptionalLimit();
    std::vector<std::unique_ptr<OrderByItem>> parseOptionalOrderBy();
    std::unique_ptr<Expr> parseOptionalOffset();

    std::unique_ptr<Expr> parseBigIntLiteral();

    std::unique_ptr<Expr> parsePrimary();

    bool isColumnConstraintStart() const;

    bool isTableConstraintStart() const;

    std::optional<std::string> parseOptionalConstraintName();
    std::unique_ptr<ConstraintExpr> parseColumnConstraint(const std::string &columnName);
    std::unique_ptr<ConstraintExpr> parseColumnConstraintBody(const std::string &columnName);

    std::vector<std::string> parseParenthesizedIdentifierList();

    std::unique_ptr<DataTypeExpr> parseDataType();
    ParsedColumnDefinition parseColumnDefinition();
    std::string parseIdentifier();
    std::vector<std::unique_ptr<ConstraintExpr>> parseTableConstraints();

    ParsedCreateTableElements parseCreateTableElements();

    std::unique_ptr<ConstraintExpr> parseTableConstraint();

    std::unique_ptr<ConstraintExpr> parseTableConstraintBody();
    ForeignKeyReference parseReferenceClause();
};
