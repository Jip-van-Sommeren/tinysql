#include "db_database.h"
#include "db_expression_evaluator.h"
#include "db_query_executor.h"
#include "db_test_directory.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace
{
    using Rows = std::vector<std::vector<Value>>;
    using std::int64_t;
    const Value null = std::monostate{};
    std::size_t checks = 0;
    std::size_t failures = 0;

    void require(bool condition, const std::string &message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    void check(const std::string &name, auto test)
    {
        ++checks;
        try
        {
            test();
        }
        catch (const std::exception &error)
        {
            ++failures;
            std::cerr << name << '\n'
                      << error.what() << '\n';
        }
    }

    std::string describe(const Value &value)
    {
        std::ostringstream output;
        output << std::setprecision(std::numeric_limits<std::float64_t>::max_digits10);
        std::visit([&](const auto &inner)
                   {
            if constexpr (std::is_same_v<std::decay_t<decltype(inner)>, std::monostate>)
                output << "NULL";
            else
                output << inner; }, value);
        output << " (variant " << value.index() << ')';
        return output.str();
    }

    void requireValue(const Value &actual, const Value &expected)
    {
        bool equal = actual == expected;
        if (actual.index() == expected.index())
        {
            if (const auto *value = std::get_if<std::float64_t>(&expected))
                equal = std::abs(std::get<std::float64_t>(actual) - *value) <=
                        1e-12 * std::max<std::float64_t>(1.0, std::abs(*value));
            if (const auto *value = std::get_if<std::float32_t>(&expected))
                equal = std::abs(std::get<std::float32_t>(actual) - *value) <=
                        1e-6F * std::max<std::float32_t>(1.0F, std::abs(*value));
        }
        require(equal, "Expected " + describe(expected) + "; got " + describe(actual));
    }

    struct QueryCase
    {
        std::string sql;
        Rows expected;
        std::vector<DataType> types{};
    };

    void checkQueries(Database &database, const std::vector<QueryCase> &queries)
    {
        for (const auto &[sql, expected, types] : queries)
            check(sql, [&]
                  {
                const auto result = database.executeSql(sql);
                require(result.returnsRows && result.affectedRows == 0, "Incorrect SELECT metadata");
                require(result.rows.size() == expected.size(), "Incorrect result row count");
                if (!types.empty())
                {
                    require(result.columns.size() == types.size(), "Incorrect output column count");
                    for (std::size_t i = 0; i < types.size(); ++i)
                        require(result.columns[i].type == types[i], "Incorrect output type at column " + std::to_string(i));
                }
                for (std::size_t row = 0; row < expected.size(); ++row)
                {
                    const auto &values = result.rows[row].values;
                    require(values.size() == expected[row].size() && values.size() == result.columns.size(),
                            "Incorrect result row width");
                    for (std::size_t column = 0; column < values.size(); ++column)
                        requireValue(values[column], expected[row][column]);
                } });
    }

    void checkRejection(Database &database, const std::string &sql, QueryErrorCode code)
    {
        check(sql, [&]
              {
            const auto result = database.tryExecuteSql(sql);
            require(!result, "Accepted invalid query");
            require(result.error().code == code, "Wrong error category: " + result.error().message); });
    }

    void testText(Database &database)
    {
        checkQueries(database, {{"SELECT id, lower(label), UpPeR(label) FROM samples ORDER BY id;",
                                 {{1, null, null}, {2, std::string{"alpha"}, std::string{"ALPHA"}}, {3, std::string{"beta"}, std::string{"BETA"}}, {4, std::string{}, std::string{}}, {5, std::string{"mixed 123 !"}, std::string{"MIXED 123 !"}}, {6, std::string{"alpha"}, std::string{"ALPHA"}}},
                                 {DataType::Int, DataType::Text, DataType::Text}},
                                {"SELECT LOWER(UPPER(label)), UPPER(LOWER(label)) FROM samples WHERE id = 2;",
                                 {{std::string{"alpha"}, std::string{"ALPHA"}}}},
                                {"SELECT LOWER(' A-z_09! '), UPPER(' A-z_09! ') FROM samples WHERE id = 1;",
                                 {{std::string{" a-z_09! "}, std::string{" A-Z_09! "}}}},
                                {"SELECT id FROM samples WHERE LOWER(label) = 'alpha' ORDER BY id;", {{2}, {6}}},
                                {"SELECT UPPER(label) AS folded FROM samples WHERE id = 2 OR id = 3 ORDER BY folded;",
                                 {{std::string{"ALPHA"}}, {std::string{"BETA"}}}},
                                {"SELECT LOWER(label), COUNT(*) FROM samples GROUP BY LOWER(label) "
                                 "ORDER BY LOWER(label) NULLS FIRST;",
                                 {{null, int64_t{1}}, {std::string{}, int64_t{1}}, {std::string{"alpha"}, int64_t{2}}, {std::string{"beta"}, int64_t{1}}, {std::string{"mixed 123 !"}, int64_t{1}}}},
                                {"SELECT COUNT(LOWER(label)), COUNT(UPPER(label)) FROM samples;", {{int64_t{5}, int64_t{5}}}},
                                {"SELECT label FROM samples WHERE id = 2;", {{std::string{"aLPha"}}}}});
    }

    void testNumeric(Database &database)
    {
        checkQueries(database, {{"SELECT aBs(number), ABS(big), ABS(approximate), ABS(amount) FROM samples WHERE id = 2;",
                                 {{5, int64_t{5000000000}, 1.25, DecimalValue{125, 2}}},
                                 {DataType::Int, DataType::BigInt, DataType::Double, DataType::Decimal}},
                                {"SELECT ABS(number), ROUND(amount), ROUND(approximate, 2) FROM samples WHERE id = 1;",
                                 {{null, null, null}}},
                                {"SELECT ABS(ABS(number)), ABS(0) FROM samples WHERE id = 2;", {{5, 0}}},
                                {"SELECT ROUND(number), ROUND(big, 2) FROM samples WHERE id = 2;",
                                 {{-5, int64_t{-5000000000}}},
                                 {DataType::Int, DataType::BigInt}},
                                {"SELECT rOuNd(amount), ROUND(amount, 1), ROUND(amount, 3) FROM samples WHERE id = 2;",
                                 {{DecimalValue{-1, 0}, DecimalValue{-13, 1}, DecimalValue{-1250, 3}}},
                                 {DataType::Decimal, DataType::Decimal, DataType::Decimal}},
                                {"SELECT ROUND(approximate) FROM samples WHERE id = 2;", {{-1.0}}, {DataType::Double}},
                                {"SELECT ROUND(approximate, 1) FROM samples WHERE id = 2;", {{-1.3}}, {DataType::Double}},
                                {"SELECT ROUND(1.25, 1), ROUND(-1.25, 1), ROUND(9.995, 2), ROUND(1.24, 1) "
                                 "FROM samples WHERE id = 1;",
                                 {{DecimalValue{13, 1}, DecimalValue{-13, 1}, DecimalValue{10, 0}, DecimalValue{12, 1}}}},
                                {"SELECT ROUND(ABS(amount), 1) FROM samples WHERE id = 2;", {{DecimalValue{13, 1}}}},
                                {"SELECT number, amount FROM samples WHERE id = 2;", {{-5, DecimalValue{-125, 2}}}}});
        for (const std::string expression : {"ABS(-2147483647 - 1)", "ABS(-9223372036854775807 - 1)"})
            checkRejection(database, "SELECT " + expression + " FROM samples WHERE id = 1;", QueryErrorCode::Numeric);

        check("ROUND preserves the requested decimal scale", [&]
              {
            const auto result = database.executeSql("SELECT ROUND(amount, 3) FROM samples WHERE id = 2;");
            require(result.rows.size() == 1 && result.rows[0].values.size() == 1, "Incorrect ROUND result shape");
            const auto *decimal = std::get_if<DecimalValue>(&result.rows[0].values[0]);
            require(decimal && decimal->coefficient == -1250 && decimal->scale == 3, "ROUND lost its decimal scale"); });

        // FLOAT and SMALLINT are not stored yet; exercise their scalar value paths directly.
        struct NumericCase
        {
            DataType type;
            Value input;
            Value absolute;
            Value rounded;
        };
        for (const NumericCase &sample : std::vector<NumericCase>{
                 {DataType::SmallInt, std::int16_t{-5}, std::int16_t{5}, std::int16_t{-5}},
                 {DataType::Int, -5, 5, -5},
                 {DataType::BigInt, int64_t{-5000000000}, int64_t{5000000000}, int64_t{-5000000000}},
                 {DataType::Float, std::float32_t{-1.25F}, std::float32_t{1.25F}, std::float32_t{-1}},
                 {DataType::Double, -1.25, 1.25, -1.0},
                 {DataType::Decimal, DecimalValue{-125, 2}, DecimalValue{125, 2}, DecimalValue{-1, 0}}})
        {
            for (const auto id : {FunctionId::Abs, FunctionId::Round})
                check(std::string{id == FunctionId::Abs ? "ABS" : "ROUND"} + " on " + describe(sample.input), [&]
                      {
                    std::vector<std::unique_ptr<BoundExpr>> arguments;
                    arguments.push_back(std::make_unique<BoundLiteralExpr>(sample.input, sample.type));
                    const BoundFunctionCall function{id, FunctionCategory::Scalar, std::move(arguments), sample.type};
                    requireValue(evaluateValue(function, Row{}), id == FunctionId::Abs ? sample.absolute : sample.rounded); });
        }
    }

    void testAggregates(Database &database)
    {
        check("Anonymous subquery projections", [&] {
            const auto result = database.executeSql(
                "SELECT (SELECT MAX(id) FROM samples), EXISTS (SELECT number FROM empty_samples), "
                "id IN (SELECT id FROM samples), -(SELECT MAX(id) FROM samples) AS negated, "
                "ABS(id + (SELECT MAX(id) FROM samples)) IS NULL FROM samples WHERE id = 1;");
            require(result.columns.size() == 5 && result.rows.size() == 1, "Incorrect result shape");
            for (const auto i : {0, 1, 2, 4})
                require(result.columns.at(i).name.empty(), "Expected an anonymous column");
            require(result.columns.at(3).name == "negated", "Lost explicit alias");
            require(result.rows.front().values == std::vector<Value>{6, false, true, -6, false},
                    "Incorrect subquery result");
        });
        checkQueries(database, {
            {"SELECT SUM(id + (SELECT MAX(id) FROM samples)) AS total FROM samples;",
             {{int64_t{57}}}},
            {"SELECT id FROM samples WHERE id IN (SELECT id FROM samples WHERE id = 2) "
             "AND EXISTS (SELECT id FROM samples) AND (SELECT number FROM empty_samples) IS NULL;",
             {{2}}}
        });
        checkQueries(database, {{"SELECT COUNT(*), COUNT(number), COUNT(label), COUNT(NULL), SUM(number), SUM(big) FROM samples;",
                                 {{int64_t{6}, int64_t{3}, int64_t{5}, int64_t{0}, int64_t{11}, int64_t{5000000006}}},
                                 {DataType::BigInt, DataType::BigInt, DataType::BigInt, DataType::BigInt, DataType::BigInt, DataType::BigInt}},
                                {"SELECT SUM(approximate), SUM(amount) FROM samples;", {{3.75, DecimalValue{375, 2}}}, {DataType::Double, DataType::Decimal}},
                                {"SELECT aVg(number), AVG(big), AVG(approximate) FROM samples;", {{11.0 / 3.0, 5000000006.0 / 3.0, 1.25}}, {DataType::Double, DataType::Double, DataType::Double}},
                                {"SELECT AVG(amount) FROM samples;", {{DecimalValue{125, 2}}}, {DataType::Decimal}},
                                {"SELECT MIN(number) FROM samples;", {{-5}}, {DataType::Int}},
                                {"SELECT MAX(number) FROM samples;", {{8}}, {DataType::Int}},
                                {"SELECT MIN(big) FROM samples;", {{int64_t{-5000000000}}}, {DataType::BigInt}},
                                {"SELECT MAX(big) FROM samples;", {{int64_t{5000000003}}}, {DataType::BigInt}},
                                {"SELECT MIN(approximate) FROM samples;", {{-1.25}}, {DataType::Double}},
                                {"SELECT MAX(approximate) FROM samples;", {{2.5}}, {DataType::Double}},
                                {"SELECT MIN(amount) FROM samples;", {{DecimalValue{-125, 2}}}, {DataType::Decimal}},
                                {"SELECT MAX(amount) FROM samples;", {{DecimalValue{250, 2}}}, {DataType::Decimal}},
                                {"SELECT MAX(number) FROM samples WHERE id = 2;", {{-5}}},
                                {"SELECT MIN(number), MAX(number), AVG(number) FROM samples WHERE id = 2;", {{-5, -5, -5.0}}},
                                {"SELECT COUNT(*), SUM(number), AVG(number), MIN(number), MAX(number) FROM samples WHERE grp = 3;",
                                 {{int64_t{2}, null, null, null, null}}},
                                {"SELECT COUNT(*), COUNT(number), SUM(number), AVG(number), MIN(number), MAX(number) "
                                 "FROM samples WHERE id < 0;",
                                 {{int64_t{0}, int64_t{0}, null, null, null, null}}},
                                {"SELECT COUNT(*), SUM(number), AVG(number), MIN(number), MAX(number) FROM empty_samples;",
                                 {{int64_t{0}, null, null, null, null}}},
                                {"SELECT grp, COUNT(number), SUM(number), AVG(number) FROM samples GROUP BY grp ORDER BY grp;",
                                 {{1, int64_t{2}, int64_t{3}, 1.5}, {2, int64_t{1}, int64_t{8}, 8.0}, {3, int64_t{0}, null, null}}},
                                {"SELECT grp, MIN(number), MAX(number) FROM samples GROUP BY grp ORDER BY grp;",
                                 {{1, -5, 8}, {2, 8, 8}, {3, null, null}}},
                                {"SELECT AVG(number), AVG(number), ABS(SUM(number)) FROM samples WHERE grp = 1;",
                                 {{1.5, 1.5, int64_t{3}}}},
                                {"SELECT grp FROM samples GROUP BY grp HAVING AVG(number) > 2 ORDER BY grp;", {{2}}},
                                {"SELECT grp FROM samples GROUP BY grp HAVING MIN(number) < 0 ORDER BY grp;", {{1}}},
                                {"SELECT grp FROM samples GROUP BY grp HAVING MAX(number) = 8 ORDER BY grp;", {{1}, {2}}},
                                {"SELECT grp FROM samples GROUP BY grp ORDER BY AVG(number) DESC NULLS LAST, grp;", {{2}, {1}, {3}}},
                                {"SELECT grp FROM samples GROUP BY grp ORDER BY MIN(number) DESC NULLS LAST, grp;", {{2}, {1}, {3}}},
                                {"SELECT MAX(number) AS highest FROM samples GROUP BY grp ORDER BY highest DESC NULLS LAST;",
                                 {{8}, {8}, {null}}},
                                {"SELECT ROUND(AVG(approximate), 1), MIN(ABS(number)), MAX(ROUND(amount, 1)) FROM samples;",
                                 {{1.3, 5, DecimalValue{25, 1}}}},
                                {"SELECT AVG(number) FROM samples WHERE id < 0 GROUP BY grp;", {}},
                                {"SELECT grp FROM samples GROUP BY grp HAVING AVG(number) IS NULL;", {{3}}}});
    }

    void testDistinct(Database &database)
    {
        database.executeSql("CREATE TABLE readings (amount DECIMAL, observed DATETIMEOFFSET);");
        database.executeSql("INSERT INTO readings VALUES "
                            "(1.0, DATETIMEOFFSET '1970-01-01 01:00:00+01:00'), "
                            "(1.00, DATETIMEOFFSET '1970-01-01 00:00:00+00:00');");
        checkQueries(database, {
            {"SELECT DISTINCT * FROM readings;", {{DecimalValue{1, 0}, DateTimeOffsetValue{0, 0}}}},
            {"SELECT DISTINCT number FROM samples ORDER BY number NULLS FIRST;",
             {{null}, {-5}, {8}}},
            {"SELECT DISTINCT grp, number FROM samples ORDER BY grp, number NULLS FIRST;",
             {{1, null}, {1, -5}, {1, 8}, {2, 8}, {3, null}}},
            {"SELECT DISTINCT LOWER(label) AS folded FROM samples WHERE label IS NOT NULL "
             "ORDER BY folded LIMIT 1 OFFSET 2;", {{std::string{"beta"}}}},
            {"SELECT DISTINCT * FROM empty_samples;", {}},
            {"SELECT COUNT(number), COUNT(DISTINCT number), SUM(DISTINCT number), AVG(DISTINCT number) "
             "FROM samples;", {{int64_t{3}, int64_t{2}, int64_t{3}, 1.5}}},
            {"SELECT COUNT(DISTINCT number), SUM(DISTINCT number) FROM samples WHERE grp = 3;",
             {{int64_t{0}, null}}},
            {"SELECT grp, COUNT(DISTINCT grp), SUM(DISTINCT number) FROM samples "
             "GROUP BY grp HAVING COUNT(DISTINCT number) > 0 ORDER BY grp;",
             {{1, int64_t{1}, int64_t{3}}, {2, int64_t{1}, int64_t{8}}}},
            {"SELECT DISTINCT MAX(number) AS highest FROM samples GROUP BY grp "
             "ORDER BY highest DESC NULLS LAST LIMIT 1 OFFSET 1;", {{null}}},
            {"SELECT 1 / (id - 2) FROM samples ORDER BY id LIMIT 1;", {{-1}}}
        });
        check("DISTINCT aggregate column name", [&] {
            const auto result = database.executeSql("SELECT COUNT(number), COUNT(DISTINCT number) FROM samples;");
            require(result.columns.at(0).name == "COUNT(number)" &&
                    result.columns.at(1).name == "COUNT(DISTINCT number)", "Incorrect aggregate column names");
        });
        checkRejection(database, "SELECT COUNT(DISTINCT *) FROM samples;", QueryErrorCode::Validation);
        checkRejection(database, "SELECT ABS(DISTINCT number) FROM samples;", QueryErrorCode::Validation);
    }

    void testCorrelated(Database &database)
    {
        checkQueries(database, {
            {"SELECT o.id FROM samples AS o WHERE EXISTS "
             "(SELECT i.id FROM samples AS i WHERE i.id = o.id AND i.grp = 2) ORDER BY o.id;", {{4}}},
            {"SELECT o.id, o.number IN (SELECT i.number FROM samples AS i WHERE i.id = o.id AND i.grp = 1) "
             "FROM samples AS o ORDER BY o.id;",
             {{1, null}, {2, true}, {3, true}, {4, false}, {5, false}, {6, false}}},
            {"SELECT (SELECT d.* FROM samples LIMIT 1) FROM (SELECT id FROM samples) AS d ORDER BY d.id LIMIT 2;",
             {{1}, {2}}},
            {"SELECT (SELECT (SELECT o.id FROM samples LIMIT 1) FROM samples LIMIT 1) "
             "FROM samples AS o ORDER BY o.id;", {{1}, {2}, {3}, {4}, {5}, {6}}},
            {"SELECT (SELECT o.id FROM samples AS o ORDER BY o.id DESC LIMIT 1) "
             "FROM samples AS o ORDER BY o.id LIMIT 2;", {{6}, {6}}},
            {"SELECT (SELECT SUM(o.id + i.id) FROM samples AS i WHERE i.id = o.id) "
             "FROM samples AS o ORDER BY o.id LIMIT 2;", {{int64_t{2}}, {int64_t{4}}}},
            {"SELECT (SELECT COUNT(*) FROM samples AS i JOIN samples AS j "
             "ON j.id = i.id AND j.grp = o.grp) FROM samples AS o ORDER BY o.id;",
             {{int64_t{3}}, {int64_t{3}}, {int64_t{3}}, {int64_t{1}}, {int64_t{2}}, {int64_t{2}}}},
            {"SELECT (SELECT o.grp FROM samples LIMIT 1) AS g FROM samples AS o GROUP BY o.grp "
             "HAVING (SELECT o.grp FROM samples LIMIT 1) > 1 ORDER BY g DESC;", {{3}, {2}}},
            {"SELECT (SELECT i.id FROM samples AS i WHERE i.id = o.number) FROM samples AS o "
             "WHERE o.id = 1;", {{null}}}
        });
        checkRejection(database, "SELECT (SELECT o.id FROM samples LIMIT 1) FROM samples AS o GROUP BY o.grp;",
                       QueryErrorCode::Validation);
        checkRejection(database, "SELECT * FROM samples AS o CROSS JOIN (SELECT o.id FROM samples) AS d;",
                       QueryErrorCode::Validation);
    }

    void testValidation(Database &database)
    {
        for (const std::string name : {"COUNT", "SUM", "AVG", "MIN", "MAX", "ABS", "ROUND", "LOWER", "UPPER"})
        {
            for (const std::string arguments : {"", "number, number, number"})
                checkRejection(database, "SELECT " + name + "(" + arguments + ") FROM samples;", QueryErrorCode::Validation);
            if (name != "ROUND")
                checkRejection(database, "SELECT " + name + "(number, number) FROM samples;", QueryErrorCode::Validation);
            if (name != "COUNT")
                checkRejection(database, "SELECT " + name + "(*) FROM samples;", QueryErrorCode::Validation);
        }
        for (const std::string name : {"SUM", "AVG", "MIN", "MAX", "ABS", "ROUND"})
            for (const std::string argument : {"label", "TRUE"})
                checkRejection(database, "SELECT " + name + "(" + argument + ") FROM samples WHERE id < 0;",
                               QueryErrorCode::Validation);
        for (const std::string expression : {"LOWER(number)", "UPPER(TRUE)", "ROUND(label, 1)",
                                             "ROUND(approximate, 1.5)", "ROUND(approximate, label)", "ROUND(approximate, TRUE)",
                                             "ROUND(approximate, ABS(1))", "ROUND(approximate, NULL)",
                                             "NO_SUCH_FUNCTION(number)"})
            checkRejection(database, "SELECT " + expression + " FROM samples WHERE id < 0;", QueryErrorCode::Validation);
        for (const std::string sql : {
                 "SELECT ROUND(approximate, digits) FROM samples WHERE id = 2;",
                 "SELECT ROUND(1.25, big_digits) FROM samples WHERE id = 2;",
                 "SELECT ROUND(approximate, big_digits) FROM samples WHERE id = 2;",
                 "SELECT ROUND(1.25, digits) FROM samples WHERE id = 1;",
                 "SELECT ROUND(1, digits) FROM samples WHERE id = 1;"})
            checkRejection(database, sql, QueryErrorCode::Validation);
        for (const std::string name : {"COUNT", "SUM", "AVG", "MIN", "MAX"})
        {
            checkRejection(database, "SELECT number FROM samples WHERE " + name + "(number) > 0;",
                           QueryErrorCode::Validation);
            checkRejection(database, "SELECT COUNT(*) FROM samples GROUP BY " + name + "(number);",
                           QueryErrorCode::Validation);
            checkRejection(database, "SELECT " + name + "(COUNT(*)) FROM samples;", QueryErrorCode::Validation);
        }
    }
}

int main(int argc, char **argv)
try
{
    const std::string group = argc == 1 ? "all" : argv[1];
    require(argc <= 2 && (group == "all" || group == "text" || group == "numeric" ||
                          group == "aggregate" || group == "distinct" || group == "correlated" || group == "validation"),
            "Unknown test group");
    TestDirectory directory{"db-functions"};
    auto database = Database::create(directory.path / "db", "functions");
    database.executeSql("CREATE TABLE samples (id INT, grp INT, number INT, big BIGINT, "
                        "approximate DOUBLE, amount DECIMAL, label TEXT, digits INT, big_digits BIGINT);");
    database.executeSql("INSERT INTO samples VALUES "
                        "(1, 1, NULL, NULL, NULL, NULL, NULL, NULL, NULL), "
                        "(2, 1, -5, -5000000000, -1.25, -1.25, 'aLPha', 1, 1), "
                        "(3, 1, 8, 5000000003, 2.50, 2.50, 'Beta', 1, 1), "
                        "(4, 2, 8, 5000000003, 2.50, 2.50, '', 0, 0), "
                        "(5, 3, NULL, NULL, NULL, NULL, 'MiXeD 123 !', NULL, NULL), "
                        "(6, 3, NULL, NULL, NULL, NULL, 'ALPHA', 2, 2);");
    database.executeSql("CREATE TABLE empty_samples (number INT);");
    if (group == "all" || group == "text")
        testText(database);
    if (group == "all" || group == "numeric")
        testNumeric(database);
    if (group == "all" || group == "aggregate")
        testAggregates(database);
    if (group == "all" || group == "distinct")
        testDistinct(database);
    if (group == "all" || group == "correlated")
        testCorrelated(database);
    if (group == "all" || group == "validation")
        testValidation(database);
    std::cout << group << ": " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
catch (const std::exception &error)
{
    std::cerr << "Function test setup failed: " << error.what() << '\n';
    return 1;
}
