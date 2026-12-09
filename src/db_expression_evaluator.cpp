#include "db_expression_evaluator.h"
#include "db_query_executor.h"
#include "db_query_exception.h"

#include "db_decimal.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>
#include <chrono>

#include <cctype>

namespace
{

    template <typename T>
    constexpr bool isExactNumericValue =
        std::is_same_v<T, std::int32_t> ||
        std::is_same_v<T, std::int64_t> ||
        std::is_same_v<T, DecimalValue>;

    template <typename T>
    constexpr bool isNumericValue =
        isExactNumericValue<T> ||
        std::is_same_v<T, std::float32_t> ||
        std::is_same_v<T, std::float64_t>;

    template <typename T>
    constexpr bool isTemporalValue =
        std::is_same_v<T, DateValue> ||
        std::is_same_v<T, DateTimeOffsetValue>;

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

    DecimalValue asDecimal(const Value &value)
    {
        if (const auto *decimal = std::get_if<DecimalValue>(&value))
        {
            return *decimal;
        }
        if (const auto *integer = std::get_if<std::int32_t>(&value))
        {
            return decimalFromInt64(*integer);
        }
        if (const auto *integer = std::get_if<std::int64_t>(&value))
        {
            return decimalFromInt64(*integer);
        }
        throw std::runtime_error("Expected an exact numeric value");
    }

    std::int64_t asInt64(const Value &value)
    {
        if (const auto *integer = std::get_if<std::int32_t>(&value))
        {
            return *integer;
        }
        if (const auto *integer = std::get_if<std::int64_t>(&value))
        {
            return *integer;
        }
        throw std::runtime_error("Expected an integer value");
    }

    std::float64_t asFloat64(const Value &value)
    {
        return std::visit(
            [](const auto &inner) -> std::float64_t
            {
                using T = std::decay_t<decltype(inner)>;
                if constexpr (std::is_same_v<T, DecimalValue>)
                {
                    return decimalToFloat64(inner);
                }
                else if constexpr (
                    std::is_same_v<T, std::int32_t> ||
                    std::is_same_v<T, std::int64_t> ||
                    std::is_same_v<T, std::float32_t> ||
                    std::is_same_v<T, std::float64_t>)
                {
                    return static_cast<std::float64_t>(inner);
                }
                else
                {
                    throw std::runtime_error("Expected a numeric value");
                }
            },
            value);
    }

    std::int64_t checkedAdd(std::int64_t left, std::int64_t right)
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

    std::int64_t checkedSubtract(std::int64_t left, std::int64_t right)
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

    std::int64_t checkedMultiply(std::int64_t left, std::int64_t right)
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

    std::int64_t evaluateIntegerArithmetic(
        BinaryOperator op,
        std::int64_t left,
        std::int64_t right)
    {
        switch (op)
        {
        case BinaryOperator::Add:
            return checkedAdd(left, right);
        case BinaryOperator::Subtract:
            return checkedSubtract(left, right);
        case BinaryOperator::Multiply:
            return checkedMultiply(left, right);
        case BinaryOperator::Divide:
            if (right == 0)
            {
                throw QueryException(QueryErrorCode::Numeric, "Division by zero");
            }
            if (left == std::numeric_limits<std::int64_t>::min() &&
                right == -1)
            {
                throw QueryNumericOverflow("Integer expression overflow");
            }
            return left / right;

        default:
            throw std::runtime_error("Unsupported arithmetic operator");
        }
    }

    Value evaluateArithmetic(
        BinaryOperator op,
        const Value &left,
        const Value &right,
        DataType resultType)
    {
        if (std::holds_alternative<std::monostate>(left) ||
            std::holds_alternative<std::monostate>(right))
        {
            return std::monostate{};
        }

        switch (resultType)
        {
        case DataType::Int:
        {
            const std::int64_t result = evaluateIntegerArithmetic(
                op,
                asInt64(left),
                asInt64(right));
            if (result < std::numeric_limits<std::int32_t>::min() ||
                result > std::numeric_limits<std::int32_t>::max())
            {
                throw QueryNumericOverflow("Integer expression overflow");
            }
            return static_cast<std::int32_t>(result);
        }

        case DataType::BigInt:
            return evaluateIntegerArithmetic(
                op,
                asInt64(left),
                asInt64(right));

        case DataType::Float:
        case DataType::Double:
        {
            const std::float64_t lhs = asFloat64(left);
            const std::float64_t rhs = asFloat64(right);
            std::float64_t result;
            switch (op)
            {
            case BinaryOperator::Add:
                result = lhs + rhs;
                break;
            case BinaryOperator::Subtract:
                result = lhs - rhs;
                break;
            case BinaryOperator::Multiply:
                result = lhs * rhs;
                break;
            case BinaryOperator::Divide:
                if (rhs == 0)
                {
                    throw QueryException(QueryErrorCode::Numeric, "Division by zero");
                }
                result = lhs / rhs;
                break;
            default:
                throw std::runtime_error("Unsupported arithmetic operator");
            }

            if (resultType == DataType::Float)
            {
                return static_cast<std::float32_t>(result);
            }
            return result;
        }

        case DataType::Decimal:
        {
            const DecimalValue lhs = asDecimal(left);
            const DecimalValue rhs = asDecimal(right);
            switch (op)
            {
            case BinaryOperator::Add:
                return addDecimals(lhs, rhs);
            case BinaryOperator::Subtract:
                return subtractDecimals(lhs, rhs);
            case BinaryOperator::Multiply:
                return multiplyDecimals(lhs, rhs);
            case BinaryOperator::Divide:
                if (rhs.coefficient == 0)
                {
                    throw QueryException(QueryErrorCode::Numeric, "Division by zero");
                }
                return divideDecimals(lhs, rhs);
            default:
                throw std::runtime_error("Unsupported arithmetic operator");
            }
        }

        default:
            throw std::runtime_error("Arithmetic requires numeric operands");
        }
    }

    template <typename T>
    DecimalValue exactAsDecimal(const T &value)
    {
        if constexpr (std::is_same_v<T, DecimalValue>)
        {
            return value;
        }
        else
        {
            return decimalFromInt64(static_cast<std::int64_t>(value));
        }
    }

    bool applyComparison(
        BinaryOperator op,
        const auto &left,
        const auto &right)
    {
        switch (op)
        {
        case BinaryOperator::Gt:
            return left > right;
        case BinaryOperator::Ge:
            return left >= right;
        case BinaryOperator::Lt:
            return left < right;
        case BinaryOperator::Le:
            return left <= right;
        case BinaryOperator::Eq:
            return left == right;
        case BinaryOperator::Ne:
            return left != right;
        default:
            throw std::runtime_error("Unsupported comparison operator");
        }
    }

    SqlTruth asSqlTruth(const Value &value)
    {
        if (std::holds_alternative<std::monostate>(value))
        {
            return SqlTruth::Unknown;
        }
        if (const auto *boolean = std::get_if<bool>(&value))
        {
            return *boolean ? SqlTruth::True : SqlTruth::False;
        }
        throw QueryException(QueryErrorCode::Validation, "Expected a boolean or NULL in a logical expression");
    }

    Value truthAsValue(SqlTruth truth)
    {
        // Boolean expressions use NULL to represent UNKNOWN in a result row.
        switch (truth)
        {
        case SqlTruth::True:
            return true;
        case SqlTruth::False:
            return false;
        case SqlTruth::Unknown:
            return std::monostate{};
        }
        throw std::runtime_error("Invalid SQL truth value");
    }

    SqlTruth compareValues(
        BinaryOperator op,
        const Value &left,
        const Value &right)
    {
        return std::visit(
            [op](const auto &lhs, const auto &rhs) -> SqlTruth
            {
                using L = std::decay_t<decltype(lhs)>;
                using R = std::decay_t<decltype(rhs)>;

                if constexpr (std::is_same_v<L, std::monostate> ||
                              std::is_same_v<R, std::monostate>)
                {
                    return SqlTruth::Unknown;
                }
                else if constexpr (
                    isTemporalValue<L> && isTemporalValue<R> &&
                    (std::is_same_v<L, DateTimeOffsetValue> ||
                     std::is_same_v<R, DateTimeOffsetValue>))
                {
                    const auto toUtcMilliseconds = [](const auto &value)
                        -> std::int64_t
                    {
                        using T = std::decay_t<decltype(value)>;

                        if constexpr (std::is_same_v<T, DateValue>)
                            return dateToUtcMilliseconds(value);
                        else
                            return value.msSinceEpoch;
                    };

                    return applyComparison(
                               op,
                               toUtcMilliseconds(lhs),
                               toUtcMilliseconds(rhs))
                               ? SqlTruth::True
                               : SqlTruth::False;
                }
                else if constexpr (!std::is_same_v<L, R>)
                {
                    if constexpr (isExactNumericValue<L> &&
                                  isExactNumericValue<R>)
                    {
                        const bool result = applyComparison(
                            op,
                            exactAsDecimal(lhs),
                            exactAsDecimal(rhs));
                        return result ? SqlTruth::True : SqlTruth::False;
                    }
                    else if constexpr (isNumericValue<L> && isNumericValue<R>)
                    {
                        const auto toFloat = [](const auto &value)
                        {
                            using T = std::decay_t<decltype(value)>;
                            if constexpr (std::is_same_v<T, DecimalValue>)
                            {
                                return decimalToFloat64(value);
                            }
                            else
                            {
                                return static_cast<std::float64_t>(value);
                            }
                        };
                        return applyComparison(op, toFloat(lhs), toFloat(rhs))
                                   ? SqlTruth::True
                                   : SqlTruth::False;
                    }

                    else
                    {
                        throw QueryException(QueryErrorCode::Validation, "Cannot compare values of different types");
                    }
                }
                else
                {
                    return applyComparison(op, lhs, rhs)
                               ? SqlTruth::True
                               : SqlTruth::False;
                }
            },
            left,
            right);
    }

    Value evaluateAbs(const Value &value)
    {
        if (std::holds_alternative<std::monostate>(value))
        {
            return std::monostate{};
        }
        if (const auto *integer = std::get_if<std::int16_t>(&value))
        {
            if (*integer == std::numeric_limits<std::int16_t>::min())
            {
                throw QueryNumericOverflow("ABS result is out of range");
            }
            return static_cast<std::int16_t>(std::abs(*integer));
        }
        if (const auto *integer = std::get_if<std::int32_t>(&value))
        {
            if (*integer == std::numeric_limits<std::int32_t>::min())
            {
                throw QueryNumericOverflow("ABS result is out of range");
            }
            return static_cast<std::int32_t>(std::abs(*integer));
        }
        if (const auto *integer = std::get_if<std::int64_t>(&value))
        {
            if (*integer == std::numeric_limits<std::int64_t>::min())
            {
                throw QueryNumericOverflow("ABS result is out of range");
            }
            return static_cast<std::int64_t>(std::abs(*integer));
        }
        if (const auto *floating = std::get_if<std::float32_t>(&value))
        {
            return static_cast<std::float32_t>(std::fabs(*floating));
        }
        if (const auto *floating = std::get_if<std::float64_t>(&value))
        {
            return static_cast<std::float64_t>(std::fabs(*floating));
        }
        if (const auto *decimal = std::get_if<DecimalValue>(&value))
        {
            return decimalAbs(*decimal);
        }
        throw std::runtime_error("ABS requires a numeric argument");
    }
    std::string str_tolower(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c)
                       { return std::tolower(c); } // correct
        );
        return s;
    }

    std::string str_toupper(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c)
                       { return std::toupper(c); } // correct
        );
        return s;
    }

    Value evaluateUpper(const Value &value)
    {
        if (std::holds_alternative<std::monostate>(value))
        {
            return std::monostate{};
        }
        if (const auto *stringValue = std::get_if<std::string>(&value))
        {

            return Value{str_toupper(*stringValue)};
        }
        throw std::logic_error("This is checked in validation, cannot be anything else");
    }

    Value evaluateLower(const Value &value)
    {
        if (std::holds_alternative<std::monostate>(value))
        {
            return std::monostate{};
        }
        if (const auto *stringValue = std::get_if<std::string>(&value))
        {
            return Value{str_tolower(*stringValue)};
        }
        throw std::logic_error("This is checked in validation, cannot be anything else");
    }

    template <std::floating_point T>
    T roundToScale(T value, std::int32_t scale = 0)
    {
        const double factor = std::pow(10.0, scale);

        return static_cast<T>(
            std::round(static_cast<double>(value) * factor) / factor);
    }

    Value evaluateRound(const std::vector<Value> &values)
    {
        if (std::holds_alternative<std::monostate>(values[0]))
        {
            return values[0];
        }
        if (std::holds_alternative<std::int16_t>(values[0]))
        {

            return values[0];
        }
        if (std::holds_alternative<std::int32_t>(values[0]))
        {

            return values[0];
        }
        if (std::holds_alternative<std::int64_t>(values[0]))
        {
            return values[0];
        }
        if (const auto *floating = std::get_if<std::float32_t>(&values[0]))
        {
            if (values.size() == 2)
            {
                if (const auto *scale = std::get_if<std::int64_t>(&values[1]))
                {
                    if (*scale > std::numeric_limits<std::int32_t>::max())
                        throw QueryException(QueryErrorCode::Validation, "scale too big");
                    return roundToScale<std::float32_t>(*floating, static_cast<std::int32_t>(*scale));
                }
                if (const auto *scale = std::get_if<std::int16_t>(&values[1]))
                {
                    return roundToScale<std::float32_t>(*floating, static_cast<std::int32_t>(*scale));
                }

                if (const auto *scale = std::get_if<std::int32_t>(&values[1]))
                    return roundToScale<std::float32_t>(*floating, *scale);
                if (std::holds_alternative<std::monostate>(values[1]))
                    return std::monostate{};
                throw QueryException(QueryErrorCode::Syntax, "Round arg 1 must be numeric, arg 2 must be integer or null type");
            }
            return roundToScale<std::float32_t>(*floating);
        }
        if (const auto *floating = std::get_if<std::float64_t>(&values[0]))
        {
            if (values.size() == 2)
            {
                if (const auto *scale = std::get_if<std::int64_t>(&values[1]))
                {
                    if (*scale > std::numeric_limits<std::int32_t>::max())
                        throw QueryException(QueryErrorCode::Validation, "scale too big");
                    return roundToScale<std::float64_t>(*floating, static_cast<std::int32_t>(*scale));
                }
                if (const auto *scale = std::get_if<std::int32_t>(&values[1]))
                    return roundToScale<std::float64_t>(*floating, *scale);

                if (const auto *scale = std::get_if<std::int16_t>(&values[1]))
                {
                    return roundToScale<std::float64_t>(*floating, static_cast<std::int32_t>(*scale));
                }

                if (std::holds_alternative<std::monostate>(values[1]))
                    return std::monostate{};

                throw std::logic_error("Unreachable");
            }
            return roundToScale<std::float64_t>(*floating);
        }
        if (const auto *decimal = std::get_if<DecimalValue>(&values[0]))
        {
            if (values.size() == 2)
            {
                if (const auto *scale = std::get_if<std::int64_t>(&values[1]))
                {
                    if (*scale > std::numeric_limits<std::int32_t>::max())
                        throw QueryException(QueryErrorCode::Validation, "scale too big");
                    return decimalScale(*decimal, static_cast<std::int32_t>(*scale));
                }

                if (const auto *scale = std::get_if<std::int16_t>(&values[1]))
                {

                    return decimalScale(*decimal, static_cast<std::int32_t>(*scale));
                }
                if (const auto *scale = std::get_if<std::int32_t>(&values[1]))
                    return decimalScale(*decimal, *scale);

                if (std::holds_alternative<std::monostate>(values[1]))
                    return std::monostate{};

                throw std::logic_error("Unreachable");
            }
            return decimalScale(*decimal);
        }

        throw std::runtime_error("Round requires a numeric argument");
    }
    Value evaluateScalarFunction(
        const BoundFunctionCall &function,
        const std::vector<Value> &arguments)
    {
        switch (function.id)
        {
        case FunctionId::Abs:

            return evaluateAbs(arguments[0]);
        case FunctionId::Lower:

            return evaluateLower(arguments[0]);

        case FunctionId::Upper:

            return evaluateUpper(arguments[0]);

        case FunctionId::Round:

            return evaluateRound(arguments);

        default:
            throw std::runtime_error("Scalar function is not supported yet");
        }
    }

    Value evaluateUnary(const BoundUnaryExpr &unary, const EvaluationContext &frame, SubqueryContext *context)
    {
        Value operand = evaluateValue(*unary.operand, frame, context);
        if (unary.op == UnaryOperator::Not)
        {
            const SqlTruth truth = asSqlTruth(operand);
            if (truth == SqlTruth::Unknown)
            {
                return truthAsValue(SqlTruth::Unknown);
            }
            return truth == SqlTruth::False;
        }

        if (std::holds_alternative<std::monostate>(operand))
        {
            return std::monostate{};
        }

        if (unary.op == UnaryOperator::Positive)
        {
            return operand;
        }

        switch (unary.type())
        {
        case DataType::Int:
        {
            const std::int32_t value = std::get<std::int32_t>(operand);
            if (value == std::numeric_limits<std::int32_t>::min())
            {
                throw QueryNumericOverflow("Integer negation overflow");
            }
            return static_cast<std::int32_t>(-value);
        }
        case DataType::BigInt:
        {
            const std::int64_t value = std::get<std::int64_t>(operand);
            if (value == std::numeric_limits<std::int64_t>::min())
            {
                throw QueryNumericOverflow("BIGINT negation overflow");
            }
            return -value;
        }
        case DataType::Float:
            return static_cast<std::float32_t>(
                -std::get<std::float32_t>(operand));
        case DataType::Double:
            return static_cast<std::float64_t>(
                -std::get<std::float64_t>(operand));
        case DataType::Decimal:
            return negateDecimal(std::get<DecimalValue>(operand));
        default:
            throw std::runtime_error("Unary '-' requires a numeric operand");
        }
    }
}
static const SubqueryResult &evaluateSubquery(const BoundSelect &query, BoundExprKind kind,
                                              const EvaluationContext &frame, SubqueryContext *context)
{
    if (!context)
        throw std::logic_error("Subquery context is required for subquery evaluation");

    if (query.outerColumns.empty())
    {
        const auto cached = context->cache.find(&query);
        if (cached != context->cache.end())
            return cached->second;
    }

    auto result = context->executor.execute(query, context->storage, &frame);
    SubqueryResult value;
    if (kind == BoundExprKind::ExistsSubquery)
        value = Value{!result.rows.empty()};
    else if (kind == BoundExprKind::InSubquery)
    {
        auto &values = value.emplace<std::vector<Value>>();
        values.reserve(result.rows.size());
        for (auto &row : result.rows)
            values.push_back(std::move(row.values.front()));
    }
    else
    {
        if (result.rows.size() > 1)
            throw QueryException(QueryErrorCode::Validation, "Scalar subquery returned more than one row");
        value = result.rows.empty() ? Value{std::monostate{}} : std::move(result.rows.front().values.front());
    }
    return context->cache.insert_or_assign(&query, std::move(value)).first->second;
}

std::size_t groupedColumnIndex(const std::vector<std::unique_ptr<BoundExpr>> &keys, ColumnId columnIndex)
{
    for (std::size_t i = 0; i < keys.size(); ++i)
    {
        const auto *key = dynamic_cast<const BoundColumnExpr *>(keys[i].get());
        if (key && key->scopeDepth == 0 && key->columnIndex == columnIndex)
            return i;
    }
    throw QueryException(QueryErrorCode::Validation, "Outer column requires GROUP BY");
}

Value evaluateValue(const BoundExpr &expr, const EvaluationContext &frame, SubqueryContext *context)
{
    switch (expr.kind())
    {
    case BoundExprKind::Literal:
        return static_cast<const BoundLiteralExpr &>(expr).value;

    case BoundExprKind::ColumnReference:
    {
        const auto &column = static_cast<const BoundColumnExpr &>(expr);
        const EvaluationContext *source = &frame;
        for (std::uint32_t i = 0; i < column.scopeDepth; ++i)
        {
            source = source->parent;
            if (!source)
                throw std::logic_error("Bound column refers to a missing outer row");
        }
        if (column.scopeDepth && source->groupKeys)
        {
            return source->row.values.at(groupedColumnIndex(*source->groupKeys, column.columnIndex));
        }
        return source->row.values.at(column.columnIndex);
    }

    case BoundExprKind::FunctionCall:
    {
        const auto &function = static_cast<const BoundFunctionCall &>(expr);
        if (function.category == FunctionCategory::Aggregate)
        {
            throw std::runtime_error(
                "Aggregate function cannot be evaluated per row");
        }

        std::vector<Value> arguments;
        arguments.reserve(function.arguments.size());
        for (const auto &argument : function.arguments)
        {
            arguments.push_back(evaluateValue(*argument, frame, context));
        }
        return evaluateScalarFunction(function, arguments);
    }

    case BoundExprKind::Binary:
    {
        const auto &binary = static_cast<const BoundBinaryExpr &>(expr);
        Value left = evaluateValue(*binary.left, frame, context);

        if (binary.op == BinaryOperator::And)
        {
            const SqlTruth lhs = asSqlTruth(left);
            if (lhs == SqlTruth::False)
            {
                return false;
            }
            const SqlTruth rhs = asSqlTruth(evaluateValue(*binary.right, frame, context));
            if (rhs == SqlTruth::False)
            {
                return false;
            }
            return truthAsValue(
                lhs == SqlTruth::Unknown || rhs == SqlTruth::Unknown
                    ? SqlTruth::Unknown
                    : SqlTruth::True);
        }
        if (binary.op == BinaryOperator::Or)
        {
            const SqlTruth lhs = asSqlTruth(left);
            if (lhs == SqlTruth::True)
            {
                return true;
            }
            const SqlTruth rhs = asSqlTruth(evaluateValue(*binary.right, frame, context));
            if (rhs == SqlTruth::True)
            {
                return true;
            }
            return truthAsValue(
                lhs == SqlTruth::Unknown || rhs == SqlTruth::Unknown
                    ? SqlTruth::Unknown
                    : SqlTruth::False);
        }

        Value right = evaluateValue(*binary.right, frame, context);
        switch (binary.op)
        {
        case BinaryOperator::Add:
        case BinaryOperator::Subtract:
        case BinaryOperator::Multiply:
        case BinaryOperator::Divide:
            return evaluateArithmetic(
                binary.op,
                left,
                right,
                binary.type());

        case BinaryOperator::Eq:
        case BinaryOperator::Ne:
        case BinaryOperator::Gt:
        case BinaryOperator::Ge:
        case BinaryOperator::Lt:
        case BinaryOperator::Le:
            return truthAsValue(compareValues(binary.op, left, right));

        case BinaryOperator::And:
        case BinaryOperator::Or:
            break;
        }
        throw std::runtime_error("Unsupported binary operator");
    }

    case BoundExprKind::Unary:
        return evaluateUnary(static_cast<const BoundUnaryExpr &>(expr), frame, context);

    case BoundExprKind::IsNull:
    {
        const auto &isNull = static_cast<const BoundIsNullExpr &>(expr);
        const bool result = std::holds_alternative<std::monostate>(
            evaluateValue(*isNull.operand, frame, context));
        return isNull.negated ? !result : result;
    }

    case BoundExprKind::ExistsSubquery:
    {
        const auto &exists = static_cast<const BoundExistsSubqueryExpr &>(expr);
        return std::get<Value>(evaluateSubquery(*exists.query, expr.kind(), frame, context));
    }
    case BoundExprKind::InSubquery:
    {
        const auto &in = static_cast<const BoundInSubqueryExpr &>(expr);

        const auto lhs = evaluateValue(*in.operand, frame, context);
        const auto &candidates = std::get<std::vector<Value>>(evaluateSubquery(*in.query, expr.kind(), frame, context));

        if (candidates.empty())
            return Value{false};

        if (std::holds_alternative<std::monostate>(lhs))
            return Value{std::monostate{}};

        auto result = SqlTruth::False;
        for (const Value &rhs : candidates)
        {
            const auto match = compareValues(BinaryOperator::Eq, lhs, rhs);
            if (match == SqlTruth::True)
                return Value{true};
            if (match == SqlTruth::Unknown)
                result = SqlTruth::Unknown;
        }
        return truthAsValue(result);
    }
    case BoundExprKind::ScalarSubquery:
    {
        const auto &scalar = static_cast<const BoundScalarSubqueryExpr &>(expr);
        return std::get<Value>(evaluateSubquery(*scalar.query, expr.kind(), frame, context));
    }
    }

    throw std::runtime_error("Unknown bound expression kind");
}

bool evaluatePredicate(const BoundExpr &expr, const EvaluationContext &frame,
                       SubqueryContext *subqueries)
{
    return asSqlTruth(evaluateValue(expr, frame, subqueries)) == SqlTruth::True;
}