#include "db_query_validator.h"
#include "db_query_exception.h"
#include "db_decimal.h"
#include "db_expression_evaluator.h"

#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <unordered_set>
#include <algorithm>
#include <cctype>
#include <string>
#include <uuid/uuid.h>
#include <algorithm>
#include <variant>
#include <chrono>

namespace
{

    DateValue parseDate(const std::string &rawDate)
    {
        const auto daysSinceDate = Parser::dateToDays(rawDate);
        return DateValue{daysSinceDate};
    }

    DateTimeOffsetValue parseDateTimeOffset(const std::string &rawDateTimeOffset)
    {
        const auto [msSinceEpoch, offset] = Parser::dateTimeOffsetToMilliseconds(rawDateTimeOffset);
        return DateTimeOffsetValue{.msSinceEpoch = msSinceEpoch, .minutesOffset = offset};
    }

    void convertTemporalLiteral(std::unique_ptr<BoundExpr> &operand)
    {
        if (operand->type() != DataType::Text ||
            operand->kind() != BoundExprKind::Literal)
            return;

        const auto &literal =
            static_cast<const BoundLiteralExpr &>(*operand);
        const auto &text = std::get<std::string>(literal.value);

        std::istringstream input{text};
        std::chrono::year_month_day date{};
        std::chrono::from_stream(input, "%F", date);

        const bool dateOnly =
            !input.fail() &&
            date.ok() &&
            input.peek() == std::char_traits<char>::eof();

        if (dateOnly)
        {
            operand = std::make_unique<BoundLiteralExpr>(
                parseDate(text), DataType::Date);
        }
        else
        {
            operand = std::make_unique<BoundLiteralExpr>(
                parseDateTimeOffset(text), DataType::DateTimeOffset);
        }
    }

    std::int64_t dateToUtcMilliseconds(const DateValue &date)
    {
        using namespace std::chrono;

        const local_days midnight{days{date.daysSinceEpoch}};
        const auto *zone = current_zone();

        if (zone->get_info(midnight).result != local_info::unique)
        {
            throw QueryException(
                QueryErrorCode::Validation,
                "Date has an ambiguous or nonexistent local midnight");
        }

        const auto utc = zone->to_sys(midnight);

        return static_cast<std::int64_t>(
            duration_cast<milliseconds>(
                utc.time_since_epoch())
                .count());
    }

    void convertDateLiteral(std::unique_ptr<BoundExpr> &operand)
    {
        if (operand->type() != DataType::Text || operand->kind() != BoundExprKind::Literal)
            return;
        const auto &literal = static_cast<const BoundLiteralExpr &>(*operand);
        const auto date = parseDate(std::get<std::string>(literal.value));
        operand = std::make_unique<BoundLiteralExpr>(date, DataType::Date);
    }

    void convertDateTimeOffsetLiteral(std::unique_ptr<BoundExpr> &operand)
    {
        if (operand->type() != DataType::Text ||
            operand->kind() != BoundExprKind::Literal)
            return;

        const auto &literal =
            static_cast<const BoundLiteralExpr &>(*operand);
        const auto &text = std::get<std::string>(literal.value);

        std::istringstream input{text};
        std::chrono::year_month_day date{};
        std::chrono::from_stream(input, "%F", date);

        const bool dateOnly =
            !input.fail() &&
            date.ok() &&
            input.peek() == std::char_traits<char>::eof();

        const auto value = parseDateTimeOffset(
            dateOnly ? text + " 00:00:00" : text);

        operand = std::make_unique<BoundLiteralExpr>(
            value, DataType::DateTimeOffset);
    }

    std::string uuidToString(const uuid_t &id)
    {
        char buffer[37]; // 36 characters + null terminator
        uuid_unparse_lower(id, buffer);
        return std::string{buffer};
    }

    bool iequals(std::string_view a, std::string_view b)
    {
        if (a.size() != b.size())
            return false;
        return std::equal(a.begin(), a.end(), b.begin(), [](char c1, char c2)
                          { return std::tolower(static_cast<unsigned char>(c1)) ==
                                   std::tolower(static_cast<unsigned char>(c2)); });
    }

    std::optional<FunctionId> resolveFunctionName(
        std::string_view name)
    {
        if (iequals(name, "COUNT"))
            return FunctionId::Count;

        if (iequals(name, "SUM"))
            return FunctionId::Sum;

        if (iequals(name, "AVG"))
            return FunctionId::Avg;

        if (iequals(name, "MIN"))
            return FunctionId::Min;

        if (iequals(name, "MAX"))
            return FunctionId::Max;

        if (iequals(name, "ABS"))
            return FunctionId::Abs;

        if (iequals(name, "UPPER"))
            return FunctionId::Upper;

        if (iequals(name, "LOWER"))
            return FunctionId::Lower;

        if (iequals(name, "ROUND"))
            return FunctionId::Round;

        return std::nullopt;
    }

    FunctionCategory resolveFunctionCategory(FunctionId id)
    {
        switch (id)
        {
        case FunctionId::Count:
        case FunctionId::Sum:
        case FunctionId::Avg:
        case FunctionId::Min:
        case FunctionId::Max:
            return FunctionCategory::Aggregate;

        case FunctionId::Abs:
        case FunctionId::Round:
        case FunctionId::Lower:
        case FunctionId::Upper:
            return FunctionCategory::Scalar;
        }

        throw std::runtime_error("Unknown function ID");
    }

    std::string resolveColumnName(
        const std::vector<std::string> &parts,
        const std::string_view &tableName)
    {
        if (parts.size() == 1)
        {
            return parts[0];
        }

        if (parts.size() == 2 && parts[0] == tableName)
        {
            return parts[1];
        }

        throw QueryException(QueryErrorCode::Validation, "Unsupported column reference");
    }

    constexpr bool isIntegerType(DataType type)
    {
        return type == DataType::SmallInt ||
               type == DataType::Int ||
               type == DataType::BigInt;
    }

    constexpr bool isFloatType(DataType type)
    {
        return type == DataType::Float ||
               type == DataType::Double;
    }

    constexpr bool isNumericType(DataType type)
    {
        return isIntegerType(type) ||
               isFloatType(type) ||
               type == DataType::Decimal;
    }

    constexpr bool canAssign(DataType source, DataType target)
    {
        return source == target ||
               source == DataType::Null ||
               (isNumericType(source) && isNumericType(target));
    }

    DataType resolveNumericResultType(
        DataType leftType,
        DataType rightType)
    {
        if (!isNumericType(leftType) ||
            !isNumericType(rightType))
        {
            throw QueryException(
                QueryErrorCode::Validation,
                "Arithmetic operands must be numeric");
        }

        if (leftType == DataType::Double ||
            rightType == DataType::Double)
        {
            return DataType::Double;
        }

        if (leftType == DataType::Float ||
            rightType == DataType::Float)
        {
            if (leftType == DataType::Decimal ||
                rightType == DataType::Decimal)
            {
                return DataType::Double;
            }

            return DataType::Float;
        }

        if (leftType == DataType::Decimal ||
            rightType == DataType::Decimal)
        {
            return DataType::Decimal;
        }

        if (leftType == DataType::BigInt ||
            rightType == DataType::BigInt)
        {
            return DataType::BigInt;
        }

        if (leftType == DataType::Int ||
            rightType == DataType::Int)
        {
            return DataType::Int;
        }

        return DataType::SmallInt;
    }

    DataType resolveBinaryResultType(
        BinaryOperator op,
        DataType leftType,
        DataType rightType)
    {
        switch (op)
        {
        case BinaryOperator::Eq:
        case BinaryOperator::Ne:
        case BinaryOperator::Lt:
        case BinaryOperator::Le:
        case BinaryOperator::Gt:
        case BinaryOperator::Ge:
            if ((((leftType == DataType::Date || leftType == DataType::DateTimeOffset) && (rightType != DataType::Date && rightType != DataType::DateTimeOffset && rightType != DataType::Null)) ||
                 ((rightType == DataType::Date || rightType == DataType::DateTimeOffset) && (leftType != DataType::Date && leftType != DataType::DateTimeOffset && leftType != DataType::Null))))
            {
                throw QueryException(
                    QueryErrorCode::Validation,
                    "Cannot compare DATE or DATETIMEOFFSET with a different type");
            }
            return DataType::Boolean;

        case BinaryOperator::And:
        case BinaryOperator::Or:
            return DataType::Boolean;

        case BinaryOperator::Add:
        case BinaryOperator::Subtract:
        case BinaryOperator::Multiply:
        case BinaryOperator::Divide:
            return resolveNumericResultType(
                leftType,
                rightType);
        }

        throw std::runtime_error(
            "Unsupported binary operator");
    }

    DataType resolveUnaryResultType(
        UnaryOperator op,
        DataType operandType)
    {
        switch (op)
        {
        case UnaryOperator::Positive:
        case UnaryOperator::Negate:
        {
            if (!isNumericType(operandType))
            {
                throw QueryException(QueryErrorCode::Validation, "Unary '+' and '-' require a numeric operand");
            }

            return operandType;
        }

        case UnaryOperator::Not:
        {
            if (operandType != DataType::Boolean &&
                operandType != DataType::Null)
            {
                throw QueryException(QueryErrorCode::Validation, "NOT requires a boolean operand");
            }

            return DataType::Boolean;
        }
        }

        throw std::runtime_error("Unsupported unary operator");
    }

    std::string_view constraintTypeToString(ConstraintType type)
    {
        switch (type)
        {
        case ConstraintType::NotNull:
            return "NN";

        case ConstraintType::Null:
            return "NL";

        case ConstraintType::Default:
            return "DF";

        case ConstraintType::PrimaryKey:
            return "PK";

        case ConstraintType::Unique:
            return "UK";

        case ConstraintType::Check:
            return "CK";
        case ConstraintType::ForeignKey:
            return "FK";
        }

        return "UNKNOWN";
    }

    std::string join(
        const std::vector<std::string> &values,
        std::string_view separator)
    {
        std::string result;

        for (std::size_t i = 0; i < values.size(); ++i)
        {
            if (i != 0)
            {
                result += separator;
            }

            result += values[i];
        }

        return result;
    }

    std::string binaryOperatorText(BinaryOperator op)
    {
        switch (op)
        {
        case BinaryOperator::Add:
            return "+";
        case BinaryOperator::Subtract:
            return "-";
        case BinaryOperator::Multiply:
            return "*";
        case BinaryOperator::Divide:
            return "/";
        case BinaryOperator::And:
            return "AND";
        case BinaryOperator::Or:
            return "OR";
        case BinaryOperator::Eq:
            return "=";
        case BinaryOperator::Ne:
            return "<>";
        case BinaryOperator::Gt:
            return ">";
        case BinaryOperator::Ge:
            return ">=";
        case BinaryOperator::Lt:
            return "<";
        case BinaryOperator::Le:
            return "<=";
        }

        throw std::runtime_error("Unknown binary operator");
    }

    int expressionPrecedence(const Expr &expr)
    {
        const auto *binary = dynamic_cast<const BinaryExpr *>(&expr);
        if (!binary)
        {
            return dynamic_cast<const UnaryExpr *>(&expr) ? 80 : 100;
        }

        switch (binary->op)
        {
        case BinaryOperator::Or:
            return 30;
        case BinaryOperator::And:
            return 40;
        case BinaryOperator::Eq:
        case BinaryOperator::Ne:
        case BinaryOperator::Gt:
        case BinaryOperator::Ge:
        case BinaryOperator::Lt:
        case BinaryOperator::Le:
            return 50;
        case BinaryOperator::Add:
        case BinaryOperator::Subtract:
            return 60;
        case BinaryOperator::Multiply:
        case BinaryOperator::Divide:
            return 70;
        }

        throw std::runtime_error("Unknown binary operator");
    }

    std::string formatNumber(const NumberValue &number)
    {
        return std::visit(
            [](const auto &value) -> std::string
            {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, DecimalLiteral>)
                {
                    return value.text;
                }
                else if constexpr (std::is_integral_v<T>)
                {
                    return std::to_string(value);
                }
                else
                {
                    std::ostringstream stream;
                    stream << value;
                    return stream.str();
                }
            },
            number);
    }

    std::string quoteString(std::string_view value)
    {
        std::string result{"'"};
        for (char character : value)
        {
            result += character;
            if (character == '\'')
            {
                result += '\'';
            }
        }
        result += '\'';
        return result;
    }

    std::string upper(std::string value)
    {
        std::transform(
            value.begin(),
            value.end(),
            value.begin(),
            [](unsigned char character)
            {
                return static_cast<char>(std::toupper(character));
            });
        return value;
    }

    std::optional<std::string> formatExpression(
        const Expr &expr,
        int parentPrecedence = 0,
        bool rightOperand = false)
    {
        if (const auto *column = dynamic_cast<const ColumnExpr *>(&expr))
        {
            return join(column->parts, ".");
        }

        if (const auto *number = dynamic_cast<const NumberExpr *>(&expr))
        {
            return formatNumber(number->value);
        }

        if (const auto *string = dynamic_cast<const StringExpr *>(&expr))
        {
            return quoteString(string->value);
        }

        if (const auto *date = dynamic_cast<const DateExpr *>(&expr))
        {
            std::ostringstream stream;
            stream << date->value;
            return "DATE " + quoteString(stream.str());
        }

        if (const auto *boolean = dynamic_cast<const BooleanExpr *>(&expr))
        {
            return boolean->value ? "TRUE" : "FALSE";
        }

        if (dynamic_cast<const NullExpr *>(&expr))
        {
            return "NULL";
        }

        if (const auto *function = dynamic_cast<const FunctionCallExpr *>(&expr))
        {
            std::string result = upper(function->name) + "(";
            if (function->distinct)
            {
                result += "DISTINCT ";
            }
            if (function->starArgument)
            {
                result += "*";
            }
            else
            {
                for (std::size_t i = 0; i < function->arguments.size(); ++i)
                {
                    if (i != 0)
                    {
                        result += ", ";
                    }
                    auto argument = formatExpression(*function->arguments[i]);
                    if (!argument)
                        return std::nullopt;
                    result += *argument;
                }
            }
            return result + ")";
        }

        if (const auto *unary = dynamic_cast<const UnaryExpr *>(&expr))
        {
            const std::string operatorText =
                unary->op == UnaryOperator::Not
                    ? "NOT "
                : unary->op == UnaryOperator::Negate ? "-"
                                                     : "+";
            auto operand = formatExpression(*unary->operand, 80);
            if (!operand)
                return std::nullopt;
            return operatorText + *operand;
        }

        if (const auto *isNull = dynamic_cast<const IsNullExpr *>(&expr))
        {
            auto operand = formatExpression(*isNull->operand, 50);
            if (!operand)
                return std::nullopt;
            return *operand +
                   (isNull->negated ? " IS NOT NULL" : " IS NULL");
        }

        if (const auto *binary = dynamic_cast<const BinaryExpr *>(&expr))
        {
            const int precedence = expressionPrecedence(expr);
            auto left = formatExpression(*binary->left, precedence);
            auto right = formatExpression(*binary->right, precedence, true);
            if (!left || !right)
                return std::nullopt;
            std::string result = *left + " " + binaryOperatorText(binary->op) + " " + *right;

            if (precedence < parentPrecedence ||
                (rightOperand && precedence == parentPrecedence))
            {
                return "(" + result + ")";
            }
            return result;
        }

        if (expr.kind() == ExprKind::ScalarSubquery || expr.kind() == ExprKind::ExistsSubquery ||
            expr.kind() == ExprKind::InSubquery)
            return std::nullopt;

        throw std::runtime_error("Cannot format unsupported expression");
    }

    bool containsColumnReference(const BoundExpr &expr)
    {
        switch (expr.kind())
        {
        case BoundExprKind::Literal:
            return false;
        case BoundExprKind::ColumnReference:
            return true;

        case BoundExprKind::Binary:
        {
            const auto *binary = static_cast<const BoundBinaryExpr *>(&expr);
            return containsColumnReference(*binary->left) ||
                   containsColumnReference(*binary->right);
        }

        case BoundExprKind::Unary:
        {
            const auto *unary = static_cast<const BoundUnaryExpr *>(&expr);
            return containsColumnReference(*unary->operand);
        }

        case BoundExprKind::FunctionCall:
        {
            const auto *function = static_cast<const BoundFunctionCall *>(&expr);
            return std::any_of(
                function->arguments.begin(), function->arguments.end(),
                [](const auto &argument)
                { return containsColumnReference(*argument); });
        }

        case BoundExprKind::IsNull:
        {
            const auto *isNull = static_cast<const BoundIsNullExpr *>(&expr);
            return containsColumnReference(*isNull->operand);
        }
        default:

            return false;
        }
    }

    bool isArithmeticOperator(BinaryOperator op)
    {
        return op == BinaryOperator::Add ||
               op == BinaryOperator::Subtract ||
               op == BinaryOperator::Multiply ||
               op == BinaryOperator::Divide;
    }
    constexpr std::uint32_t countDigits(std::int64_t value)
    {
        std::uint32_t digits = 1;

        while (value <= -10 || value >= 10)
        {
            value /= 10;
            ++digits;
        }

        return digits;
    }

    DecimalValue enforceDecimalConstraints(
        const DecimalValue &value,
        std::uint32_t precision,
        std::int32_t scale)
    {
        auto result = decimalScale(value, scale);

        if (countDigits(result.coefficient) > precision)
        {
            throw QueryNumericOverflow("Decimal precision exceeded");
        }

        return result;
    }

    std::int64_t valueToInt64Exact(const Value &value)
    {
        return std::visit(
            [](const auto &inner) -> std::int64_t
            {
                using T = std::decay_t<decltype(inner)>;
                if constexpr (std::is_same_v<T, DecimalValue>)
                {
                    const auto converted = decimalToInt64Exact(inner);
                    if (!converted)
                    {
                        throw QueryException(QueryErrorCode::Validation, "Expected an integer numeric value");
                    }
                    return *converted;
                }
                else if constexpr (std::is_same_v<T, std::int32_t> ||
                                   std::is_same_v<T, std::int64_t>)
                {
                    return inner;
                }
                else if constexpr (std::is_same_v<T, std::float32_t> ||
                                   std::is_same_v<T, std::float64_t>)
                {
                    const long double number = static_cast<long double>(inner);
                    // Use an exclusive upper bound: INT64_MAX may round to 2^63.
                    const long double limit = std::ldexp(1.0L, 63);
                    if (!std::isfinite(number) || number < -limit || number >= limit)
                    {
                        throw QueryNumericOverflow("Integer value is out of range");
                    }
                    if (std::trunc(number) != number)
                    {
                        throw QueryException(QueryErrorCode::Validation, "Expected an integer numeric value");
                    }
                    return static_cast<std::int64_t>(number);
                }
                else
                {
                    throw QueryException(QueryErrorCode::Validation, "Expected numeric value");
                }
            },
            value);
    }

    bool isNumericLiteral(const Expr &expr)
    {
        if (dynamic_cast<const NumberExpr *>(&expr))
        {
            return true;
        }

        const auto *unary = dynamic_cast<const UnaryExpr *>(&expr);
        return unary &&
               (unary->op == UnaryOperator::Positive || unary->op == UnaryOperator::Negate) &&
               isNumericLiteral(*unary->operand);
    }

    DataType numberDataType(const NumberValue &number)
    {
        return std::visit(
            [](const auto &value)
            {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, std::int16_t>)
                {
                    return DataType::SmallInt;
                }
                if constexpr (std::is_same_v<T, std::int32_t>)
                {
                    return DataType::Int;
                }
                else if constexpr (std::is_same_v<T, std::int64_t>)
                {
                    return DataType::BigInt;
                }
                else if constexpr (std::is_same_v<T, std::float32_t>)
                {
                    return DataType::Float;
                }
                else if constexpr (std::is_same_v<T, std::float64_t>)
                {
                    return DataType::Double;
                }
                else
                {
                    return DataType::Decimal;
                }
            },
            number);
    }

    Value numberToValue(const NumberValue &number)
    {
        return std::visit(
            [](const auto &value) -> Value
            {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, DecimalLiteral>)
                {
                    return Value{parseDecimalLiteral(value.text)};
                }
                else
                {
                    return Value{value};
                }
            },
            number);
    }

    std::int64_t valueToInt64(const Value &value)
    {
        if (const auto *integer = std::get_if<std::int64_t>(&value))
        {
            return *integer;
        }
        if (const auto *integer = std::get_if<std::int32_t>(&value))
        {
            return *integer;
        }
        if (const auto *integer = std::get_if<std::int16_t>(&value))
        {
            return *integer;
        }
        throw QueryException(QueryErrorCode::Validation, "Expected an integer value");
    }

    DecimalValue valueToDecimal(const Value &value)
    {
        if (const auto *decimal = std::get_if<DecimalValue>(&value))
        {
            return *decimal;
        }
        return decimalFromInt64(valueToInt64(value));
    }

    std::float64_t valueToFloat64(const Value &value)
    {
        if (const auto *floating = std::get_if<std::float32_t>(&value))
        {
            return static_cast<std::float64_t>(*floating);
        }
        if (const auto *floating = std::get_if<std::float64_t>(&value))
        {
            return *floating;
        }
        if (const auto *decimal = std::get_if<DecimalValue>(&value))
        {
            return decimalToFloat64(*decimal);
        }
        return static_cast<std::float64_t>(valueToInt64(value));
    }

    std::int64_t checkedIntegerAdd(
        std::int64_t left,
        std::int64_t right)
    {
        if ((right > 0 &&
             left > std::numeric_limits<std::int64_t>::max() - right) ||
            (right < 0 &&
             left < std::numeric_limits<std::int64_t>::min() - right))
        {
            throw QueryNumericOverflow("Integer expression overflow");
        }
        return left + right;
    }

    std::int64_t checkedIntegerSubtract(
        std::int64_t left,
        std::int64_t right)
    {
        if ((right > 0 &&
             left < std::numeric_limits<std::int64_t>::min() + right) ||
            (right < 0 &&
             left > std::numeric_limits<std::int64_t>::max() + right))
        {
            throw QueryNumericOverflow("Integer expression overflow");
        }
        return left - right;
    }

    std::int64_t checkedIntegerMultiply(
        std::int64_t left,
        std::int64_t right)
    {
        if (left == 0 || right == 0)
        {
            return 0;
        }
        if ((left == -1 &&
             right == std::numeric_limits<std::int64_t>::min()) ||
            (right == -1 &&
             left == std::numeric_limits<std::int64_t>::min()))
        {
            throw QueryNumericOverflow("Integer expression overflow");
        }
        if (left > 0)
        {
            if ((right > 0 &&
                 left > std::numeric_limits<std::int64_t>::max() / right) ||
                (right < 0 &&
                 right < std::numeric_limits<std::int64_t>::min() / left))
            {
                throw QueryNumericOverflow("Integer expression overflow");
            }
        }
        else if ((right > 0 &&
                  left < std::numeric_limits<std::int64_t>::min() / right) ||
                 (right < 0 &&
                  left < std::numeric_limits<std::int64_t>::max() / right))
        {
            throw QueryNumericOverflow("Integer expression overflow");
        }
        return left * right;
    }
}

QueryValidator::QueryValidator(const Catalog &catalog, const BindContext *parentContext)
    : catalog_(catalog), bContext_(parentContext) {}

BoundQuery QueryValidator::validate(const Statement &statement)
{
    bContext_ = BindContext{};
    auto result = std::visit(
        [&](const auto &value) -> BoundQuery
        {
            using T = std::decay_t<decltype(value)>;

            if constexpr (std::is_same_v<T, InsertStatement>)
            {
                return validateStatement(value);
            }

            else if constexpr (std::is_same_v<T, SelectStatement>)
            {
                return validateStatement(value);
            }

            else if constexpr (std::is_same_v<T, DeleteStatement>)
            {
                return validateStatement(value);
            }

            else if constexpr (std::is_same_v<T, CreateTableStatement>)
            {
                return validateStatement(value);
            }

            else if constexpr (std::is_same_v<T, UpdateStatement>)
            {
                return validateStatement(value);
            }
            else if constexpr (std::is_same_v<T, CreateIndexStatement>)
            {
                return validateStatement(value);
            }
            else if constexpr (std::is_same_v<T, DropTableStatement> ||
                               std::is_same_v<T, DropIndexStatement> ||
                               std::is_same_v<T, TruncateTableStatement>)
            {
                return validateStatement(value);
            }
            else if constexpr (std::is_same_v<T, AlterTableStatement>)
            {
                return validateStatement(value);
            }
            else
            {
                throw std::runtime_error("Unknown Statement Type");
            }
        },
        statement

    );
    return result;
}

BoundUpdate QueryValidator::validateStatement(const UpdateStatement &statement)
{

    const auto &tableName = statement.tableName;
    if (!catalog_.tableExists(tableName))
    {
        throw QueryException(QueryErrorCode::Validation, "Table does not exist: " + tableName);
    }
    bContext_ = createBindContext(tableName);

    std::vector<BoundAssignment> boundAssignments{};
    boundAssignments.reserve(statement.assignments.size());

    for (const auto &assignment : statement.assignments)
    {
        const auto &colName = resolveColumnName(assignment.target->parts, tableName);
        const auto &column = bContext_.resolveColumn(colName, tableName);

        auto value = bindExpr(*assignment.value);
        if (column.type == DataType::Date)
        {
            convertDateLiteral(value);
            if (!canAssign(value->type(), column.type))
                throw QueryException(QueryErrorCode::Validation, "Expected a date or date string for column: " + column.name);
        }
        if (column.type == DataType::DateTimeOffset)
        {
            convertDateTimeOffsetLiteral(value);
            if (!canAssign(value->type(), column.type))
                throw QueryException(QueryErrorCode::Validation, "Expected a datetime or datetime string for column: " + column.name);
        }
        boundAssignments.push_back({.columnId = column.columnIndex, .expr = std::move(value)});
    }

    std::unique_ptr<BoundExpr> where;

    if (statement.where)
    {
        where = bindExpr(*statement.where);
    }

    return BoundUpdate{
        .tableName = tableName,
        .assignments = std::move(boundAssignments),
        .where = std::move(where)};
}

BoundDelete QueryValidator::validateStatement(const DeleteStatement &statement)
{
    if (!statement.from || std::holds_alternative<EmptyTableRef>(statement.from->value))
    {
        throw QueryException(QueryErrorCode::Validation, "DELETE requires a FROM clause");
    }

    if (!std::holds_alternative<NamedTableRef>(statement.from->value))
    {
        throw QueryException(QueryErrorCode::Validation, "Only single-table DELETE is supported");
    }
    auto tableRef = bindTableRef(*statement.from);

    std::unique_ptr<BoundExpr> where;

    if (statement.where)
    {
        where = bindExpr(*statement.where);
    }

    return BoundDelete{
        .from = std::make_unique<BoundTableRef>(std::move(tableRef)),
        .where = std::move(where)};
}

BoundTableRef QueryValidator::bindTableRef(const TableRef &tableRef)
{
    auto result = std::visit(
        [&](const auto &value) -> BoundTableRef
        {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, NamedTableRef>)
            {
                if (!catalog_.tableExists(value.name))
                    throw QueryException(QueryErrorCode::Validation, "Table does not exist: " + value.name);
                bContext_.insert(value.name, value.alias, catalog_.getTableHeader(value.name));

                return BoundTableRef{.value = BoundNamedTableRef{value.name, value.alias}};
            }
            else if constexpr (std::is_same_v<T, DerivedTableRef>)
            {
                QueryValidator inner{catalog_};
                auto boundSelect = inner.validateStatement(value.query);
                std::vector<Column> derivedTableColumns{};
                derivedTableColumns.reserve(boundSelect.projections.size());
                for (const auto &projection : boundSelect.projections)
                {
                    auto *columnExpr = static_cast<const BoundColumnExpr *>(projection.expr.get());
                    if (!columnExpr)
                    {
                        throw QueryException(QueryErrorCode::Validation, "Derived table projection must be a column reference");
                    }
                    Column column{};
                    column.name = projection.outputName;
                    column.type = projection.expr->type();
                    column.nullable = true; // The projection may produce NULL.
                    column.columnIndex = static_cast<ColumnId>(derivedTableColumns.size());
                    derivedTableColumns.push_back(std::move(column));
                }
                bContext_.insert(value.alias, value.alias, derivedTableColumns);
                return BoundTableRef{.value = BoundDerivedTableRef{std::make_unique<BoundSelect>(std::move(boundSelect)), value.alias}};
            }
            else if constexpr (std::is_same_v<T, JoinTableRef>)
            {
                auto left = bindTableRef(*value.left);

                auto right = bindTableRef(*value.right);

                std::unique_ptr<BoundExpr> expr;
                if (value.condition) // CROSS JOIN has no ON condition.
                {
                    expr = bindExpr(*value.condition);
                }
                auto pLeft = std::make_unique<BoundTableRef>(std::move(left));
                auto pRight = std::make_unique<BoundTableRef>(std::move(right));

                return BoundTableRef{
                    .value = BoundJoinTableRef{
                        std::move(pLeft),
                        std::move(pRight),
                        value.type,
                        std::move(expr)}};
            }
            else
            {
                throw std::runtime_error("A table reference is required");
            }
        },
        tableRef.value);

    return result;
}

BoundSelect QueryValidator::validateStatement(const SelectStatement &statement)
{
    if (!statement.from || std::holds_alternative<EmptyTableRef>(statement.from->value))
    {
        throw QueryException(QueryErrorCode::Validation, "SELECT requires a FROM clause");
    }
    auto distinct = statement.distinct;
    auto tableRef = bindTableRef(*statement.from);
    std::unique_ptr<BoundExpr> where;

    if (statement.where)
    {
        where = bindExpr(*statement.where);
    }

    std::vector<BoundSelectItem> projections;

    const auto addColumnProjection = [&projections](const ResolvedColumn &resolvedColumn)
    {
        projections.push_back(BoundSelectItem{
            .expr = std::make_unique<BoundColumnExpr>(
                resolvedColumn.context.pos,
                resolvedColumn.context.column.type,
                resolvedColumn.scopeDepth),
            .outputName = resolvedColumn.context.column.name});
    };

    for (const std::unique_ptr<SelectItem> &item : statement.selectList)
    {
        if (dynamic_cast<const WildcardSelectItem *>(item.get()))
        {
            for (const ColumnContext &columnContext : bContext_.wildCardSelect())
            {
                addColumnProjection({columnContext, 0});
            }
            continue;
        }

        if (const auto *qualifiedWildcard =
                dynamic_cast<const QualifiedWildcardSelectItem *>(item.get()))
        {
            if (qualifiedWildcard->qualifierParts.size() != 1)
            {
                throw QueryException(QueryErrorCode::Validation, "Unknown table qualifier in wildcard");
            }
            const auto &name = qualifiedWildcard->qualifierParts[0];
            for (const auto &column : bContext_.qualifiedWildCardSelect(name))
            {
                addColumnProjection(column);
            }
            continue;
        }

        if (const auto *exprItem = dynamic_cast<const ExprSelectItem *>(item.get()))
        {
            const auto *columnExpr =
                dynamic_cast<const ColumnExpr *>(exprItem->expr.get());

            auto boundExpr = bindExpr(*exprItem->expr, true);
            std::string outputName = exprItem->alias;
            if (outputName.empty() && columnExpr)
                outputName = columnExpr->parts.back();
            else if (outputName.empty())
            {
                outputName = formatExpression(*exprItem->expr).value_or("");
            }

            projections.push_back(BoundSelectItem{
                .expr = std::move(boundExpr),
                .outputName = std::move(outputName)});
            continue;
        }

        throw std::runtime_error("Unsupported SELECT item");
    }
    std::vector<std::unique_ptr<BoundExpr>> groupBy{};
    groupBy.reserve(statement.groupBy.size());
    if (!statement.groupBy.empty())
    {

        for (const auto &groupByExpr : statement.groupBy)
        {
            if (isNumericLiteral(*groupByExpr))
            {
                throw QueryException(QueryErrorCode::Validation, "Positional references in GROUP BY are not supported");
            }
            groupBy.push_back(bindExpr(*groupByExpr));
        }
    }
    std::unique_ptr<BoundExpr> having{nullptr};
    if (statement.having)
    {
        having = bindExpr(*statement.having, true);
        if (having->type() != DataType::Boolean && having->type() != DataType::Null)
        {
            throw QueryException(QueryErrorCode::Validation, "Expected a boolean or NULL in HAVING");
        }
    }
    std::vector<std::unique_ptr<BoundOrderByItem>> orderBy{};
    orderBy.reserve(statement.orderBy.size());
    if (!statement.orderBy.empty())
    {

        for (const auto &orderByItem : statement.orderBy)
        {
            if (isNumericLiteral(*orderByItem->expr))
            {
                throw QueryException(
                    QueryErrorCode::Validation,
                    "Positional references in ORDER BY are not supported");
            }

            std::unique_ptr<BoundExpr> boundExpr;

            const auto *column =
                dynamic_cast<const ColumnExpr *>(orderByItem->expr.get());

            if (column && column->parts.size() == 1)
            {
                const auto &name = column->parts.front();

                for (const auto &projection : projections)
                {
                    if (projection.outputName != name)
                        continue;

                    if (boundExpr)
                    {
                        throw QueryException(
                            QueryErrorCode::Validation,
                            "Ambiguous output name in ORDER BY: " + name);
                    }

                    boundExpr = projection.expr->clone();
                }
            }

            if (!boundExpr)
            {
                boundExpr = bindExpr(*orderByItem->expr, true);
            }

            orderBy.push_back(std::make_unique<BoundOrderByItem>(
                BoundOrderByItem{
                    std::move(boundExpr),
                    orderByItem->colOrdering,
                    orderByItem->nullOrdering}));
        }
    }

    std::optional<std::int64_t> limit{};

    if (statement.limit)
    {

        limit = getLiteralValue(*statement.limit);
    }
    std::optional<std::int64_t> offset{};
    if (statement.offset)
    {

        offset = getLiteralValue(*statement.offset);
    }

    return BoundSelect{
        .outerColumns = bContext_.outerColumns,
        .distinct = distinct,
        .projections = std::move(projections),
        .from = std::make_unique<BoundTableRef>(std::move(tableRef)),

        .where = std::move(where),
        .groupBy = std::move(groupBy),
        .having = std::move(having),
        .orderBy = std::move(orderBy),
        .limit = std::move(limit),
        .offset = std::move(offset)

    };
}

std::int64_t QueryValidator::getLiteralValue(const Expr &expr)
{
    const auto argExpr = bindExpr(expr);

    if (argExpr->kind() != BoundExprKind::Literal ||
        argExpr->type() != DataType::BigInt)
    {
        throw QueryException(
            QueryErrorCode::Validation,
            "Expected a BIGINT literal in typeArgument");
    }

    const auto &literal =
        static_cast<const BoundLiteralExpr &>(*argExpr);

    return std::get<std::int64_t>(literal.value);
}

Column QueryValidator::bindColumnDefinition(
    const ColumnDefExpr &colDef,
    std::uint32_t columnIndex)
{
    Column column;
    column.name = colDef.columnName;
    column.type = colDef.dataType->type;

    column.nullable = true; // Default to nullable unless a NOT NULL constraint is found
    column.columnIndex = columnIndex;
    if (colDef.dataType->type == DataType::Decimal && !colDef.dataType->typeArguments.empty())
    {
        auto precision = getLiteralValue(*colDef.dataType->typeArguments.at(0));
        if (precision < 0)
            throw QueryException(
                QueryErrorCode::Validation,
                "Max size argument must be positive");

        if (precision > std::numeric_limits<std::uint8_t>::max())
        {
            throw QueryException(
                QueryErrorCode::Validation,
                std::format("Max size argument cannot be greater than: {}, got: {}", std::numeric_limits<std::uint8_t>::max(), precision));
        }
        column.precision = static_cast<std::uint8_t>(precision);
        if (colDef.dataType->typeArguments.size() == 2)
        {
            auto scale = getLiteralValue(*colDef.dataType->typeArguments.at(1));
            if (scale < 0)
                throw QueryException(
                    QueryErrorCode::Validation,
                    "Max precision argument must be positive");
            if (scale > std::numeric_limits<std::uint8_t>::max())
                throw QueryException(
                    QueryErrorCode::Validation,
                    std::format("Max precision argument cannot be greater than: {}, got: {}", std::numeric_limits<std::uint8_t>::max(), scale));

            column.scale = static_cast<std::uint8_t>(scale);
        }
    }
    if (colDef.dataType->type == DataType::Text && !colDef.dataType->typeArguments.empty())
    {
        auto maxLength = getLiteralValue(*colDef.dataType->typeArguments.at(0));
        if (maxLength < 0)
            throw QueryException(
                QueryErrorCode::Validation,
                "Max size argument must be positive");

        if (maxLength > std::numeric_limits<std::uint32_t>::max())
        {
            throw QueryException(
                QueryErrorCode::Validation,
                std::format("Max size argument cannot be greater than: {}, got: {}", std::numeric_limits<std::uint32_t>::max(), maxLength));
        }
        column.maxLength = static_cast<std::uint32_t>(maxLength);
    }

    return column;
}

BoundCreateIndex QueryValidator::validateStatement(
    const CreateIndexStatement &statement)
{
    if (!catalog_.tableExists(statement.tableName))
    {
        throw QueryException(QueryErrorCode::Validation, "Table does not exist: " + statement.tableName);
    }

    bContext_ = createBindContext(statement.tableName);

    std::vector<ColumnId> columnIds{};
    columnIds.reserve(statement.columns.size());
    for (const auto &columnExpr : statement.columns)
    {
        if (columnExpr->parts.size() > 1)
        {
            throw QueryException(QueryErrorCode::Validation, "Qualified column names are not allowed when creating indexes");
        }
        if (columnExpr->parts.empty())
        {
            throw QueryException(QueryErrorCode::Validation, "No Column name specified");
        }
        Column &column = bContext_.resolveColumn(columnExpr->parts.at(0), statement.tableName);
        columnIds.push_back(column.columnIndex);
    }
    return BoundCreateIndex{
        .tableName = statement.tableName,
        .name = statement.name,
        .columnIds = std::move(columnIds),
        .unique = statement.unique};
}

BoundCreateTable QueryValidator::validateStatement(
    const CreateTableStatement &statement)
{
    BoundCreateTable result;
    result.tableName = statement.tableName;

    // First pass: build all columns.
    for (const auto &columnDef : statement.columns)
    {
        if (result.columns.size() > std::numeric_limits<std::uint32_t>::max())
            throw QueryException(QueryErrorCode::Validation, "Too many table columns");
        result.columns.push_back(
            bindColumnDefinition(
                *columnDef,
                static_cast<std::uint32_t>(result.columns.size())));
    }

    bContext_.insert(statement.tableName, std::nullopt, result.columns);

    // Second pass: bind constraints.
    std::vector<BoundConstraint> boundConstraints{};
    boundConstraints.reserve(statement.constraints.size());
    for (const auto &constraint : statement.constraints)
    {
        auto boundConstraint = bindConstraintExpr(*constraint, statement.tableName);
        bContext_.insertConstraints({boundConstraint}, statement.tableName);
        boundConstraints.push_back(std::move(boundConstraint));
    }

    for (const auto &column : bContext_.getColumns(statement.tableName))
        result.columns.at(column.column.columnIndex) = column.column;
    result.constraints = std::move(boundConstraints);

    return result;
}

BoundConstraint QueryValidator::bindConstraintExpr(
    const ConstraintExpr &expr, const std::string &tableName)

{
    std::string constraintName;

    switch (expr.constraintType)
    {
    case ConstraintType::NotNull:
    {
        const auto &notNullExpr =
            static_cast<const NotNullConstraintExpr &>(expr);
        Column &column = bContext_.resolveColumn(notNullExpr.columnName, tableName);
        column.nullable = false;
        uuid_t constraintId{};
        uuid_generate(constraintId);
        constraintName = expr.constraintName.value_or(
            std::format("{}_{}_{}",
                        constraintTypeToString(notNullExpr.constraintType),
                        notNullExpr.columnName,
                        uuidToString(constraintId))); // Use a format for the constraint name if not provided
        uuid_clear(constraintId);

        return BoundNotNullConstraintExpr{
            std::move(constraintName),
            column.columnIndex};
    }

    case ConstraintType::Null:
    {
        const auto &nullExpr =
            static_cast<const NullConstraintExpr &>(expr);
        Column &column = bContext_.resolveColumn(nullExpr.columnName, tableName);
        column.nullable = true;
        uuid_t constraintId{};
        uuid_generate(constraintId);
        constraintName = expr.constraintName.value_or(
            std::format(
                "{}_{}_{}",
                constraintTypeToString(nullExpr.constraintType),
                nullExpr.columnName,
                uuidToString(constraintId)));
        uuid_clear(constraintId);

        return BoundNullConstraintExpr{
            std::move(constraintName),
            column.columnIndex};
    }

    case ConstraintType::Default:
    {
        const auto &defaultExpr =
            static_cast<const DefaultConstraintExpr &>(expr);

        Column &column = bContext_.resolveColumn(defaultExpr.columnName, tableName);
        if (bContext_.hasDefaultConstraint(column.columnIndex, tableName))
        {
            throw QueryException(QueryErrorCode::Validation, "Multiple DEFAULT constraints for column: " + column.name);
        }
        uuid_t constraintId{};
        uuid_generate(constraintId);
        constraintName = expr.constraintName.value_or(
            std::format("{}_{}_{}",
                        constraintTypeToString(defaultExpr.constraintType),
                        defaultExpr.columnName,
                        uuidToString(constraintId))); // Use a format for the constraint name if not provided
        uuid_clear(constraintId);
        auto boundValue = bindExpr(*defaultExpr.value);
        if (column.type == DataType::Date)
            convertDateLiteral(boundValue);
        if (column.type == DataType::DateTimeOffset)
            convertDateTimeOffsetLiteral(boundValue);
        if (containsColumnReference(*boundValue))
        {
            throw QueryException(QueryErrorCode::Validation, "DEFAULT expressions cannot reference table columns");
        }
        if (!canAssign(boundValue->type(), column.type))
        {
            throw QueryException(QueryErrorCode::Validation, std::format(
                                                                 "Default value type is incompatible with column '{}'",
                                                                 column.name));
        }

        return BoundDefaultConstraintExpr{
            std::move(constraintName),
            std::move(boundValue),
            column.columnIndex};
    }

    case ConstraintType::PrimaryKey:
    {
        const auto &pkExpr =
            dynamic_cast<const PrimaryKeyConstraintExpr &>(expr);

        uuid_t constraintId{};
        uuid_generate(constraintId);
        constraintName = expr.constraintName.value_or(
            std::format(
                "{}_{}",
                constraintTypeToString(pkExpr.constraintType),
                join(pkExpr.columns, "_"), uuidToString(constraintId)));
        uuid_clear(constraintId);

        std::vector<ColumnId> columnIds;
        columnIds.reserve(pkExpr.columns.size());

        std::unordered_set<ColumnId> seenColumns;

        for (const std::string &columnName : pkExpr.columns)
        {
            Column &column = bContext_.resolveColumn(columnName, tableName);

            if (!seenColumns.insert(column.columnIndex).second)
            {
                throw QueryException(QueryErrorCode::Validation, std::format(
                                                                     "Column '{}' appears more than once in primary key",
                                                                     columnName));
            }

            column.nullable = false;
            columnIds.push_back(column.columnIndex);
        }

        return BoundPrimaryKeyConstraintExpr{
            std::move(constraintName),
            std::move(columnIds)};
    }

    case ConstraintType::ForeignKey:
    {
        const auto &fkExpr = dynamic_cast<const ForeignKeyConstraintExpr &>(expr);

        std::vector<ColumnId> localColumnIds;
        localColumnIds.reserve(fkExpr.localColumns.size());

        for (const std::string &name : fkExpr.localColumns)
        {
            const Column &column = bContext_.resolveColumn(name, tableName);
            localColumnIds.push_back(column.columnIndex);
        }

        std::vector<ColumnId> referencedColumnIds;
        BindContext referencedTable = createBindContext(fkExpr.referencedTable);
        referencedColumnIds.reserve(
            fkExpr.referencedColumns.size());

        for (const std::string &name :
             fkExpr.referencedColumns)
        {
            const Column &column =
                referencedTable.resolveColumn(name, fkExpr.referencedTable);

            referencedColumnIds.push_back(column.columnIndex);
        }
        if (localColumnIds.size() != referencedColumnIds.size())
        {
            throw QueryException(QueryErrorCode::Validation, "Foreign key column count does not match referenced column count");
        }
        for (std::size_t i = 0; i < localColumnIds.size(); ++i)
        {
            const Column &local =
                bContext_.resolveColumn(localColumnIds[i], tableName);

            const Column &referenced =
                referencedTable.resolveColumn(
                    referencedColumnIds[i], fkExpr.referencedTable);

            if (local.type != referenced.type)
            {
                throw QueryException(QueryErrorCode::Validation, "Foreign key column types are incompatible");
            }
        }
        uuid_t constraintId{};
        uuid_generate(constraintId);
        constraintName = expr.constraintName.value_or(
            std::format(
                "{}_{}_{}_{}",
                constraintTypeToString(fkExpr.constraintType),
                join(fkExpr.localColumns, "_"),
                join(fkExpr.referencedColumns, "_"),
                uuidToString(constraintId)));
        return BoundForeignKeyConstraintExpr{
            std::move(constraintName),
            std::move(localColumnIds),
            fkExpr.referencedTable,
            std::move(referencedColumnIds)};
    }

    case ConstraintType::Unique:
    {
        const auto &uniqueExpr =
            dynamic_cast<const UniqueConstraintExpr &>(expr);
        uuid_t constraintId{};
        uuid_generate(constraintId);
        constraintName = expr.constraintName.value_or(
            std::format(
                "{}_{}_{}",
                constraintTypeToString(uniqueExpr.constraintType),
                join(uniqueExpr.columns, "_"),
                uuidToString(constraintId)));
        uuid_clear(constraintId);

        std::vector<ColumnId> boundColumns;
        boundColumns.reserve(uniqueExpr.columns.size());

        for (const std::string &columnName : uniqueExpr.columns)
        {
            const Column &column = bContext_.resolveColumn(columnName, tableName);
            boundColumns.push_back(column.columnIndex);
        }

        return BoundUniqueConstraintExpr{
            std::move(constraintName),
            std::move(boundColumns)};
    }

    case ConstraintType::Check:
    {
        const auto &checkExpr =
            static_cast<const CheckConstraintExpr &>(expr);
        auto condition = bindExpr(*checkExpr.condition);

        if (condition->type() != DataType::Boolean)
        {
            throw QueryException(QueryErrorCode::Validation, "CHECK condition must be boolean");
        }
        uuid_t constraintId{};
        uuid_generate(constraintId);

        constraintName = expr.constraintName.value_or(
            std::format(
                "{}_{}",
                constraintTypeToString(checkExpr.constraintType),
                uuidToString(constraintId)));

        uuid_clear(constraintId);

        return BoundCheckConstraintExpr{
            std::move(constraintName),
            std::move(condition)};
    }

    default:
        throw std::runtime_error("Unsupported constraint type");
    }
}

BoundAlterTable QueryValidator::validateStatement(const AlterTableStatement &statement)
{
    if (!catalog_.tableExists(statement.tableName))
    {
        throw QueryException(QueryErrorCode::Validation, "Table does not exist: " + statement.tableName);
    }
    const auto tableName = statement.tableName;
    bContext_ = createBindContext(tableName);
    auto result = std::visit(
        [&](const auto &alterTableAction) -> BoundAlterTableAction
        {
            using T = std::decay_t<decltype(alterTableAction)>;
            if constexpr (std::is_same_v<T, RenameTableAction>)
            {
                if (catalog_.tableExists(alterTableAction.newName))
                {
                    throw QueryException(QueryErrorCode::Validation, "Table already exists: " + alterTableAction.newName);
                }
                return BoundRenameTableAction{std::move(alterTableAction.oldName), std::move(alterTableAction.newName)};
            }
            else if constexpr (std::is_same_v<T, RenameColumnAction>)
            {
                const auto &col = bContext_.resolveColumn(alterTableAction.oldName, tableName);
                if (bContext_.resolveColumnExists(alterTableAction.newName, tableName))
                {
                    throw QueryException(QueryErrorCode::Validation, "Column already exists: " + alterTableAction.newName);
                }
                return BoundRenameColumnAction{std::move(alterTableAction.oldName), std::move(alterTableAction.newName), col.columnIndex};
            }
            else if constexpr (std::is_same_v<T, AddColumnAction>)
            {
                auto &addColumnAction = alterTableAction.columnDef;
                const auto &colDef = addColumnAction.column;

                // this needs to be rebuilt later, for now put it at the end of the list;
                auto column = bindColumnDefinition(*colDef, static_cast<std::uint32_t>(bContext_.getColumns(tableName).size()));
                if (bContext_.resolveColumnExists(column.name, tableName))
                {
                    throw QueryException(QueryErrorCode::Validation, "Column already exists: " + column.name);
                }
                auto proposedSchema = catalog_.getTableHeader(tableName);
                proposedSchema.columns.push_back(column);
                bContext_ = BindContext{};
                bContext_.insert(tableName, std::nullopt, proposedSchema);
                std::vector<BoundConstraint> boundConstraints{};
                boundConstraints.reserve(addColumnAction.constraints.size());
                for (auto &constraint : addColumnAction.constraints)
                {
                    auto bound = bindConstraintExpr(*constraint, tableName);
                    bContext_.insertConstraints({bound}, tableName);
                    boundConstraints.push_back(std::move(bound));
                }
                column = bContext_.resolveColumn(column.name, tableName);
                return BoundAddColumnAction{std::move(column), std::move(boundConstraints)};
            }

            else if constexpr (std::is_same_v<T, AddConstraintAction>)
            {
                auto boundConstraint = bindConstraintExpr(
                    *alterTableAction.constraint, tableName);
                const auto *checkConstraint = std::get_if<BoundCheckConstraintExpr>(&boundConstraint);
                if (!checkConstraint)
                {
                    throw QueryException(
                        QueryErrorCode::Validation,
                        "Only CHECK constraints can be added to existing columns");
                }
                if (bContext_.resolveConstraintExists(checkConstraint->constraintName, tableName))
                {
                    throw QueryException(QueryErrorCode::Validation, "Constraint already exists: " + checkConstraint->constraintName);
                }
                return BoundAddConstraintAction{boundConstraint};
            }
            else if constexpr (std::is_same_v<T, DropColumnAction>)
            {
                const auto &col = bContext_.resolveColumn(alterTableAction.columnName, tableName);
                return BoundDropColumnAction{col, alterTableAction.cascade};
            }
            else if constexpr (std::is_same_v<T, DropConstraintAction>)
            {
                return BoundDropConstraintAction{alterTableAction.constraintName};
            }
        },
        statement.action);

    return {statement.tableName, std::move(result)};
}

BoundDropTable QueryValidator::validateStatement(const DropTableStatement &statement)
{
    for (auto tableName : statement.tableNames)
    {
        if (!catalog_.tableExists(tableName))
        {
            throw QueryException(QueryErrorCode::Validation, "Table does not exist: " + tableName);
        }
    }
    return BoundDropTable{statement.tableNames, statement.cascade};
}

BoundDropIndex QueryValidator::validateStatement(const DropIndexStatement &statement)
{
    if (!catalog_.indexExists(statement.indexName))
    {
        throw QueryException(QueryErrorCode::Validation, "Index does not exist: " + statement.indexName);
    }
    return BoundDropIndex{statement.indexName};
}

BoundTruncateTable QueryValidator::validateStatement(const TruncateTableStatement &statement)
{
    for (auto tableName : statement.tableNames)
    {
        if (!catalog_.tableExists(tableName))
        {
            throw QueryException(QueryErrorCode::Validation, "Table does not exist: " + tableName);
        }
    }
    return BoundTruncateTable{statement.tableNames, statement.cascade};
}

BoundInsert QueryValidator::validateStatement(const InsertStatement &statement)
{
    if (!catalog_.tableExists(statement.tableName))
    {
        throw QueryException(QueryErrorCode::Validation, "Table does not exist: " + statement.tableName);
    }

    // HeaderPage schema = catalog.getTableHeader(statement.tableName);
    bContext_ = createBindContext(statement.tableName);
    const auto &columns = bContext_.getColumns(statement.tableName);
    std::vector<const Column *> targetColumns;
    std::vector<bool> suppliedColumns(columns.size(), false);
    targetColumns.reserve(
        statement.columns.empty()
            ? columns.size()
            : statement.columns.size());

    if (statement.columns.empty())
    {
        for (const ColumnContext &columnContext : columns)
        {
            targetColumns.push_back(&columnContext.column);
            suppliedColumns[columnContext.column.columnIndex] = true;
        }
    }
    else
    {
        for (const std::string &columnName : statement.columns)
        {
            const Column &column = bContext_.resolveColumn(columnName, statement.tableName);
            if (suppliedColumns[column.columnIndex])
            {
                throw QueryException(QueryErrorCode::Validation, "Duplicate INSERT column: " + column.name);
            }
            targetColumns.push_back(&column);
            suppliedColumns[column.columnIndex] = true;
        }
    }
    std::vector<Row> rows;
    rows.reserve(statement.valuesList.size());
    for (const std::vector<std::unique_ptr<Expr>> &rowValues : statement.valuesList)
    {

        if (targetColumns.size() != rowValues.size())
        {
            throw QueryException(QueryErrorCode::Validation, "INSERT column count does not match value count");
        }

        Row row{
            .values = std::vector<Value>(columns.size(), std::monostate{})};

        for (std::size_t i{0}; i < targetColumns.size(); ++i)
        {
            const Column &column = *targetColumns[i];
            const Expr &expr = *rowValues[i];
            row.values.at(column.columnIndex) = bindLiteralValue(expr, column);
        }

        for (const auto &columnContext : columns)
        {
            const auto &column = columnContext.column;
            if (!suppliedColumns[column.columnIndex])
            {
                if (const auto *defaultConstraint =
                        bContext_.findDefaultConstraint(column.columnIndex, statement.tableName))
                {
                    // Defaults are already bound and cannot reference a row.
                    const Value value = evaluateValue(*defaultConstraint->value);
                    row.values[column.columnIndex] = convertForColumn(value, column);
                }
            }

            if (!column.nullable &&
                std::holds_alternative<std::monostate>(row.values[column.columnIndex]))
            {
                throw QueryException(QueryErrorCode::Constraint, "Missing value for NOT NULL column: " + column.name);
            }
        }
        rows.push_back(std::move(row));
    }

    return BoundInsert{
        .tableName = statement.tableName,
        .rows = std::move(rows)};
}

Value QueryValidator::bindLiteralValue(
    const Expr &expr,
    const Column &targetColumn) const
{
    if (expr.kind() == ExprKind::FunctionCall)
    {
        throw QueryException(QueryErrorCode::Validation, "Function calls are not allowed in INSERT values");
    }

    if (!isNumericLiteral(expr) &&
        !dynamic_cast<const DateExpr *>(&expr) &&
        !dynamic_cast<const DateTimeOffsetExpr *>(&expr) &&
        !dynamic_cast<const StringExpr *>(&expr) &&
        !dynamic_cast<const BooleanExpr *>(&expr) &&
        !dynamic_cast<const NullExpr *>(&expr))
    {
        throw QueryException(QueryErrorCode::Validation, "INSERT values must be literals or signed numeric literals");
    }

    const auto bound = bindExpr(expr);
    return convertForColumn(evaluateValue(*bound), targetColumn);
}

Value QueryValidator::convertForColumn(
    const Value &value,
    const Column &targetColumn)
{
    if (std::holds_alternative<std::monostate>(value))
    {
        if (!targetColumn.nullable)
        {
            throw QueryException(QueryErrorCode::Constraint, "NULL provided for NOT NULL column: " + targetColumn.name);
        }

        return std::monostate{};
    }

    switch (targetColumn.type)
    {
    case DataType::Int:
    {
        const std::int64_t integer = valueToInt64Exact(value);
        if (integer < std::numeric_limits<std::int32_t>::min() ||
            integer > std::numeric_limits<std::int32_t>::max())
        {
            throw QueryException(QueryErrorCode::Numeric, "Integer value is out of range for column: " +
                                                              targetColumn.name);
        }

        return static_cast<std::int32_t>(integer);
    }
    case DataType::SmallInt:
    {
        const std::int64_t integer = valueToInt64Exact(value);
        if (integer < std::numeric_limits<std::int16_t>::min() ||
            integer > std::numeric_limits<std::int16_t>::max())
        {
            throw QueryException(QueryErrorCode::Numeric, "Integer value is out of range for column: " +
                                                              targetColumn.name);
        }

        return static_cast<std::int16_t>(integer);
    }
    case DataType::Date:
    {
        if (const auto *date = std::get_if<DateValue>(&value))
            return *date;

        if (const auto *text = std::get_if<std::string>(&value))
            return parseDate(*text); // Validate and return DateValue.

        throw QueryException(QueryErrorCode::Validation, "Expected a date or date string");
    }

    case DataType::DateTimeOffset:
    {
        if (const auto *date = std::get_if<DateTimeOffsetValue>(&value))
            return *date;

        if (const auto *text = std::get_if<std::string>(&value))
            return parseDateTimeOffset(*text); // Validate and return DateValue.

        throw QueryException(QueryErrorCode::Validation, "Expected a date or date string");
    }

    case DataType::BigInt:
    {
        return valueToInt64Exact(value);
    }

    case DataType::Decimal:
    {
        if (targetColumn.precision && targetColumn.scale)
            return enforceDecimalConstraints(valueToDecimal(value), *targetColumn.precision, *targetColumn.scale);
        return valueToDecimal(value);
    }

    case DataType::Double:
    case DataType::Float:
    {
        const std::float64_t floating = valueToFloat64(value);
        if (!std::isfinite(floating))
        {
            throw QueryNumericOverflow("Floating-point value is out of range for column: " + targetColumn.name);
        }
        if (targetColumn.type == DataType::Float)
        {
            if (std::abs(floating) > std::numeric_limits<std::float32_t>::max())
            {
                throw QueryNumericOverflow("FLOAT value is out of range for column: " + targetColumn.name);
            }
            return static_cast<std::float32_t>(floating);
        }
        return floating;
    }

    case DataType::Text:
    {
        const auto *string = std::get_if<std::string>(&value);

        if (!string)
        {
            throw QueryException(QueryErrorCode::Validation, "Expected string value for column: " + targetColumn.name);
        }

        if (targetColumn.maxLength && string->size() > *targetColumn.maxLength)
        {
            throw QueryException(QueryErrorCode::Validation, std::format("Max Size for {} is {}, got {}", targetColumn.name, *targetColumn.maxLength, string->size()));
        }

        return *string;
    }

    case DataType::Null:
        throw QueryException(QueryErrorCode::Validation, "Cannot bind non-null value to NULL column");

    case DataType::Boolean:
    {
        const auto *boolean = std::get_if<bool>(&value);
        if (!boolean)
        {
            throw QueryException(QueryErrorCode::Validation, "Expected boolean value for column: " + targetColumn.name);
        }
        return *boolean;
    }

    default:
        throw std::runtime_error("Unsupported target column type");
    }
}

Value evaluateConstantBinary(
    BinaryOperator op,
    const Value &left,
    const Value &right,
    DataType resultType)
{
    if (resultType == DataType::Decimal)
    {
        const DecimalValue lhs = valueToDecimal(left);
        const DecimalValue rhs = valueToDecimal(right);
        switch (op)
        {
        case BinaryOperator::Add:
            return addDecimals(lhs, rhs);
        case BinaryOperator::Subtract:
            return subtractDecimals(lhs, rhs);
        case BinaryOperator::Multiply:
            return multiplyDecimals(lhs, rhs);
        case BinaryOperator::Divide:
            return divideDecimals(lhs, rhs);
        default:
            break;
        }
    }

    if (resultType == DataType::Double || resultType == DataType::Float)
    {
        const std::float64_t lhs = valueToFloat64(left);
        const std::float64_t rhs = valueToFloat64(right);
        std::float64_t result;
        switch (op)
        {
        case BinaryOperator::Add:
            return result = lhs + rhs;
        case BinaryOperator::Subtract:
            return result = lhs - rhs;
        case BinaryOperator::Multiply:
            return result = lhs * rhs;
        case BinaryOperator::Divide:
            if (rhs == 0)
            {
                throw QueryException(QueryErrorCode::Numeric, "Division by zero in constant expression");
            }
            return result = lhs / rhs;
        default:
            break;
        }
        if (resultType == DataType::Float)
        {
            if (result < std::numeric_limits<std::float32_t>::min() ||
                result > std::numeric_limits<std::float32_t>::max())
            {
                throw QueryNumericOverflow("Float expression overflow");
            }
            return Value{static_cast<std::float32_t>(result)};
        }
        return Value{result};
    }

    if (resultType == DataType::Int || resultType == DataType::BigInt || resultType == DataType::SmallInt)
    {
        const std::int64_t lhs = valueToInt64(left);
        const std::int64_t rhs = valueToInt64(right);
        std::int64_t result;

        switch (op)
        {
        case BinaryOperator::Add:
            result = checkedIntegerAdd(lhs, rhs);
            break;
        case BinaryOperator::Subtract:
            result = checkedIntegerSubtract(lhs, rhs);
            break;
        case BinaryOperator::Multiply:
            result = checkedIntegerMultiply(lhs, rhs);
            break;
        case BinaryOperator::Divide:
            if (rhs == 0)
            {
                throw QueryException(QueryErrorCode::Numeric, "Division by zero in constant expression");
            }
            if (lhs == std::numeric_limits<std::int64_t>::min() && rhs == -1)
            {
                throw QueryNumericOverflow("Integer expression overflow");
            }
            result = lhs / rhs;
            break;
        default:
            throw std::runtime_error(
                "Operator is not a constant arithmetic operator");
        }

        if (resultType == DataType::Int)
        {
            if (result < std::numeric_limits<std::int32_t>::min() ||
                result > std::numeric_limits<std::int32_t>::max())
            {
                throw QueryNumericOverflow("Integer expression overflow");
            }
            return Value{static_cast<std::int32_t>(result)};
        }
        if (resultType == DataType::SmallInt)
        {
            if (result < std::numeric_limits<std::int16_t>::min() ||
                result > std::numeric_limits<std::int16_t>::max())
            {
                throw QueryNumericOverflow("Small Integer expression overflow");
            }
            return Value{static_cast<std::int16_t>(result)};
        }
        return Value{result};
    }

    throw std::runtime_error(
        "Unsupported constant arithmetic result type");
}

std::unique_ptr<BoundExpr> QueryValidator::bindExpr(
    const Expr &expr,
    bool allowAggregates) const
{
    if (const auto *column =
            dynamic_cast<const ColumnExpr *>(&expr))
    {
        const auto resolved = bContext_.resolveScopedColumn(column->parts);

        return std::make_unique<BoundColumnExpr>(
            resolved.context.pos,
            resolved.context.column.type,
            resolved.scopeDepth);
    }

    if (const auto *number = dynamic_cast<const NumberExpr *>(&expr))
    {
        return std::make_unique<BoundLiteralExpr>(
            numberToValue(number->value),
            numberDataType(number->value));
    }

    if (const auto *date = dynamic_cast<const DateExpr *>(&expr))
    {
        return std::make_unique<BoundLiteralExpr>(
            Value{date->value},
            DataType::Date);
    }

    if (const auto *date = dynamic_cast<const DateTimeOffsetExpr *>(&expr))
    {
        return std::make_unique<BoundLiteralExpr>(
            Value{date->value},
            DataType::DateTimeOffset);
    }

    if (const auto *string = dynamic_cast<const StringExpr *>(&expr))
    {
        return std::make_unique<BoundLiteralExpr>(
            Value{string->value},
            DataType::Text);
    }

    if (const auto *boolean = dynamic_cast<const BooleanExpr *>(&expr))
    {
        return std::make_unique<BoundLiteralExpr>(
            Value{boolean->value},
            DataType::Boolean);
    }

    if (dynamic_cast<const NullExpr *>(&expr))
    {
        return std::make_unique<BoundLiteralExpr>(
            Value{std::monostate{}},
            DataType::Null);
    }

    if (const auto *functionCall = dynamic_cast<const FunctionCallExpr *>(&expr))
    {
        auto id = resolveFunctionName(functionCall->name);
        if (!id)
        {
            throw QueryException(QueryErrorCode::Validation, "Unknown function: " + functionCall->name);
        }
        auto category = resolveFunctionCategory(*id);

        if (category == FunctionCategory::Aggregate && !allowAggregates)
        {
            throw QueryException(QueryErrorCode::Validation, "Aggregate functions are not allowed in this expression");
        }

        if (category == FunctionCategory::Aggregate && functionCall->starArgument && functionCall->distinct)
        {
            throw QueryException(QueryErrorCode::Validation, "DISTINCT is not allowed with '*' in aggregate functions");
        }

        if (category == FunctionCategory::Scalar && functionCall->distinct)
        {
            throw QueryException(QueryErrorCode::Validation, "DISTINCT is not allowed in scalar functions");
        }

        if (functionCall->starArgument && *id != FunctionId::Count)
        {
            throw QueryException(QueryErrorCode::Validation, "Only COUNT accepts '*' as an argument");
        }

        std::vector<std::unique_ptr<BoundExpr>> boundList;
        boundList.reserve(functionCall->arguments.size());

        for (const auto &item : functionCall->arguments)
        {
            boundList.push_back(bindExpr(
                *item,

                allowAggregates && category != FunctionCategory::Aggregate));
        }

        DataType resultType;
        switch (*id)
        {
        case FunctionId::Count:
            if (functionCall->starArgument ? !boundList.empty() : boundList.size() != 1)
            {
                throw QueryException(QueryErrorCode::Validation, "COUNT requires '*' or exactly one argument");
            }
            resultType = DataType::BigInt;
            break;

        case FunctionId::Sum:
            if (boundList.size() != 1 ||
                (!isNumericType(boundList[0]->type()) &&
                 boundList[0]->type() != DataType::Null))
            {
                throw QueryException(QueryErrorCode::Validation, "SUM requires exactly one numeric argument");
            }
            resultType = boundList[0]->type();
            if (resultType == DataType::Int || resultType == DataType::SmallInt)
            {
                resultType = DataType::BigInt;
            }
            else if (resultType == DataType::Float)
            {
                resultType = DataType::Double;
            }
            break;

        case FunctionId::Abs:
            if (boundList.size() != 1 ||
                !isNumericType(boundList[0]->type()))
            {
                throw QueryException(QueryErrorCode::Validation, "ABS requires exactly one numeric argument");
            }
            resultType = boundList[0]->type();
            break;

        case FunctionId::Avg:
            if (boundList.size() != 1 ||
                !isNumericType(boundList[0]->type()))
            {
                throw QueryException(QueryErrorCode::Validation, "ABS requires exactly one numeric argument");
            }
            resultType = boundList[0]->type();

            if (isIntegerType(boundList[0]->type()))
                resultType = DataType::Double;
            break;

        case FunctionId::Min:
            if (boundList.size() != 1 ||
                !isNumericType(boundList[0]->type()))
            {
                throw QueryException(QueryErrorCode::Validation, "ABS requires exactly one numeric argument");
            }
            resultType = boundList[0]->type();
            break;

        case FunctionId::Max:
            if (boundList.size() != 1 ||
                !isNumericType(boundList[0]->type()))
            {
                throw QueryException(QueryErrorCode::Validation, "ABS requires exactly one numeric argument");
            }
            resultType = boundList[0]->type();
            break;

        case FunctionId::Lower:
            if (boundList.size() != 1 ||
                boundList[0]->type() != DataType::Text)
            {
                throw QueryException(QueryErrorCode::Validation, "Lower requires exactly one text argument");
            }
            resultType = boundList[0]->type();
            break;

        case FunctionId::Upper:
            if (boundList.size() != 1 ||
                boundList[0]->type() != DataType::Text)
            {
                throw QueryException(QueryErrorCode::Validation, "Upper requires exactly one text argument");
            }
            resultType = boundList[0]->type();
            break;

        case FunctionId::Round:
            if (boundList.size() == 2 && (!isNumericType(boundList[0]->type()) || !isIntegerType(boundList[1]->type()) || boundList[1]->kind() != BoundExprKind::Literal))
            {
                throw QueryException(QueryErrorCode::Validation, "Round requires a numeric first argument and integer second argument");
            }
            if (boundList.size() == 1 &&
                !isNumericType(boundList[0]->type()))
            {
                throw QueryException(QueryErrorCode::Validation, "Round requires a numeric first argument");
            }
            if (boundList.size() > 2 || boundList.empty())
            {
                throw QueryException(QueryErrorCode::Validation, "Round requires at least 1 argument, at most 2 arguments");
            }
            resultType = boundList[0]->type();
            break;
        default:
            throw QueryException(QueryErrorCode::Validation, "Function is not supported yet: " + functionCall->name);
        }

        auto boundFunction = std::make_unique<BoundFunctionCall>(
            *id,
            category,
            std::move(boundList),
            resultType);
        boundFunction->starArgument = functionCall->starArgument;
        boundFunction->distinct = functionCall->distinct;
        return boundFunction;
    }

    if (const auto *isNull = dynamic_cast<const IsNullExpr *>(&expr))
    {
        return std::make_unique<BoundIsNullExpr>(
            bindExpr(*isNull->operand, allowAggregates),
            isNull->negated);
    }

    if (const auto *binary = dynamic_cast<const BinaryExpr *>(&expr))
    {
        auto leftBound = bindExpr(*binary->left, allowAggregates);
        auto rightBound = bindExpr(*binary->right, allowAggregates);
        const auto op = binary->op;

        if (op == BinaryOperator::Eq || op == BinaryOperator::Ne ||
            op == BinaryOperator::Lt || op == BinaryOperator::Le ||
            op == BinaryOperator::Gt || op == BinaryOperator::Ge)
        {

            const auto isTemporal = [](DataType type)
            {
                return type == DataType::Date ||
                       type == DataType::DateTimeOffset;
            };

            if (isTemporal(leftBound->type()) ||
                isTemporal(rightBound->type()))
            {
                convertTemporalLiteral(leftBound);
                convertTemporalLiteral(rightBound);
            }

            const auto convertDateLiteral = [](std::unique_ptr<BoundExpr> &expr)
            {
                if (expr->type() != DataType::Date ||
                    expr->kind() != BoundExprKind::Literal)
                    return;

                const auto &literal =
                    static_cast<const BoundLiteralExpr &>(*expr);
                const auto &date = std::get<DateValue>(literal.value);

                expr = std::make_unique<BoundLiteralExpr>(
                    DateTimeOffsetValue{
                        .msSinceEpoch = dateToUtcMilliseconds(date),
                        .minutesOffset = 0},
                    DataType::DateTimeOffset);
            };

            if (leftBound->type() == DataType::DateTimeOffset)
                convertDateLiteral(rightBound);
            else if (rightBound->type() == DataType::DateTimeOffset)
                convertDateLiteral(leftBound);
        }
        DataType resultType = resolveBinaryResultType(
            binary->op,
            leftBound->type(),
            rightBound->type());

        if (isArithmeticOperator(binary->op) &&
            leftBound->kind() == BoundExprKind::Literal &&
            rightBound->kind() == BoundExprKind::Literal)
        {
            const auto &leftLiteral =
                static_cast<const BoundLiteralExpr &>(*leftBound);

            const auto &rightLiteral =
                static_cast<const BoundLiteralExpr &>(*rightBound);

            Value result = evaluateConstantBinary(
                binary->op,
                leftLiteral.value,
                rightLiteral.value,
                resultType);

            return std::make_unique<BoundLiteralExpr>(
                std::move(result),
                resultType);
        }

        return std::make_unique<BoundBinaryExpr>(
            binary->op,
            std::move(leftBound),
            std::move(rightBound),
            resultType);
    }

    if (const auto *unary = dynamic_cast<const UnaryExpr *>(&expr))
    {
        auto operand = bindExpr(
            *unary->operand,
            allowAggregates);

        DataType resultType = resolveUnaryResultType(
            unary->op,
            operand->type());
        if (operand->kind() == BoundExprKind::Literal)
        {
            const auto &literal =
                static_cast<const BoundLiteralExpr &>(*operand);

            if (unary->op == UnaryOperator::Positive)
            {
                return std::make_unique<BoundLiteralExpr>(
                    literal.value,
                    resultType);
            }

            if (unary->op == UnaryOperator::Negate)
            {
                if (resultType == DataType::Int)
                {
                    const std::int32_t value =
                        std::get<std::int32_t>(literal.value);

                    if (value == std::numeric_limits<std::int32_t>::min())
                    {
                        throw QueryNumericOverflow(
                            "Integer negation overflow");
                    }

                    return std::make_unique<BoundLiteralExpr>(
                        Value{-value},
                        DataType::Int);
                }

                if (resultType == DataType::SmallInt)
                {
                    const std::int16_t value =
                        std::get<std::int16_t>(literal.value);

                    if (value == std::numeric_limits<std::int16_t>::min())
                    {
                        throw QueryNumericOverflow(
                            "Small Integer negation overflow");
                    }

                    return std::make_unique<BoundLiteralExpr>(
                        Value{-value},
                        DataType::SmallInt);
                }

                if (resultType == DataType::BigInt)
                {
                    const std::int64_t value =
                        std::get<std::int64_t>(literal.value);

                    if (value == std::numeric_limits<std::int64_t>::min())
                    {
                        throw QueryNumericOverflow(
                            "BIGINT negation overflow");
                    }

                    return std::make_unique<BoundLiteralExpr>(
                        Value{-value},
                        DataType::BigInt);
                }

                if (resultType == DataType::Decimal)
                {
                    return std::make_unique<BoundLiteralExpr>(
                        Value{negateDecimal(
                            std::get<DecimalValue>(literal.value))},
                        DataType::Decimal);
                }

                if (resultType == DataType::Double)
                {
                    return std::make_unique<BoundLiteralExpr>(
                        Value{-std::get<std::float64_t>(literal.value)},
                        DataType::Double);
                }
            }
        }

        return std::make_unique<BoundUnaryExpr>(
            unary->op,
            std::move(operand),
            resultType);
    }

    if (expr.kind() == ExprKind::ScalarSubquery)
    {
        QueryValidator inner{catalog_, &bContext_};
        const auto &scalarSubquery = static_cast<const ScalarSubqueryExpr &>(expr);
        auto boundSelect = inner.validateStatement(scalarSubquery.query);
        if (boundSelect.projections.size() != 1)
            throw QueryException(QueryErrorCode::Validation, "SCALAR subquery must return exactly one column");
        return std::make_unique<BoundScalarSubqueryExpr>(std::make_shared<BoundSelect>(std::move(boundSelect)));
    }
    if (expr.kind() == ExprKind::ExistsSubquery)
    {
        QueryValidator inner{catalog_, &bContext_};
        const auto &existsSubquery = static_cast<const ExistsSubqueryExpr &>(expr);
        auto boundSelect = inner.validateStatement(existsSubquery.query);
        return std::make_unique<BoundExistsSubqueryExpr>(std::make_shared<BoundSelect>(std::move(boundSelect)));
    }
    if (expr.kind() == ExprKind::InSubquery)
    {
        QueryValidator inner{catalog_, &bContext_};
        const auto &inSubquery = static_cast<const InSubqueryExpr &>(expr);
        auto boundSelect = inner.validateStatement(inSubquery.query);
        if (boundSelect.projections.size() != 1)
            throw QueryException(QueryErrorCode::Validation, "IN subquery must return exactly one column");
        return std::make_unique<BoundInSubqueryExpr>(bindExpr(*inSubquery.operand, allowAggregates), std::make_shared<BoundSelect>(std::move(boundSelect)));
    }

    throw std::runtime_error("Unsupported expression");
}
