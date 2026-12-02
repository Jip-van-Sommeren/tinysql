#include "db_database.h"
#include "db_expression_evaluator.h"
#include "db_query_executor.h"
#include "db_test_directory.h"

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <optional>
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
            std::cerr << name << '\n' << error.what() << '\n';
        }
    }

    Statement parse(const std::string &sql)
    {
        return Parser{Lexer{sql}.tokenize()}.parseStatement();
    }

    std::string describe(const Rows &rows)
    {
        std::ostringstream output;
        for (const auto &row : rows)
        {
            output << '[';
            for (const auto &value : row)
            {
                std::visit([&](const auto &inner)
                {
                    if constexpr (std::is_same_v<std::decay_t<decltype(inner)>, std::monostate>)
                        output << "NULL";
                    else
                        output << inner;
                }, value);
                output << " (type " << value.index() << ") ";
            }
            output << "] ";
        }
        return output.str();
    }

    void requireRows(const QueryResult &result, const Rows &expected)
    {
        require(result.returnsRows && result.affectedRows == 0, "Incorrect SELECT result metadata");
        Rows actual;
        for (const auto &row : result.rows)
        {
            require(row.values.size() == result.columns.size(), "Result row does not match output schema");
            actual.push_back(row.values);
        }
        // Preserve row order and duplicates; queries use tie-breakers where needed.
        require(actual == expected, "Expected " + describe(expected) + "; got " + describe(actual));
    }

    struct QueryCase
    {
        std::string sql;
        Rows expected;
    };

    void checkQueries(Database &database, const std::vector<QueryCase> &queries)
    {
        for (const auto &[sql, expected] : queries)
            check(sql, [&] { requireRows(database.executeSql(sql), expected); });
    }

    void checkRejection(Database &database, const std::string &sql, QueryErrorCode code)
    {
        check(sql, [&]
        {
            const auto result = database.tryExecuteSql(sql);
            require(!result, "Accepted invalid query");
            require(result.error().code == code, "Wrong error category: " + result.error().message);
        });
    }

    void testParser(Database &database)
    {
        check("Absent clauses", []
        {
            const auto statement = parse("SELECT id FROM items;");
            const auto &select = std::get<SelectStatement>(statement);
            require(select.orderBy.empty() && !select.limit && !select.offset, "Absent clauses were populated");
        });
        check("Sort expressions and per-item options", []
        {
            const auto statement = parse(
                "SELECT id FROM items ORDER BY value + 1 DESC NULLS LAST, "
                "id ASC NULLS FIRST, label;");
            const auto &terms = std::get<SelectStatement>(statement).orderBy;
            require(terms.size() == 3, "Sort terms were lost");
            require(terms[0]->expr->kind() == ExprKind::Binary &&
                        terms[0]->colOrdering == ColumnOrdering::Desc &&
                        terms[0]->nullOrdering == NullOrdering::Last, "Incorrect first sort term");
            const auto *column = dynamic_cast<const ColumnExpr *>(terms[1]->expr.get());
            require(column && column->parts == std::vector<std::string>{"id"} &&
                        terms[1]->colOrdering == ColumnOrdering::Asc &&
                        terms[1]->nullOrdering == NullOrdering::First, "Incorrect second sort term");
            require(terms[2]->colOrdering == ColumnOrdering::Default &&
                        terms[2]->nullOrdering == NullOrdering::Default, "Sort options leaked between terms");
        });
        for (const std::string clause : {"LIMIT", "OFFSET"})
        {
            for (const int64_t count : {int64_t{0}, int64_t{10}, int64_t{2147483648},
                                       std::numeric_limits<int64_t>::max()})
            {
                const auto sql = "SELECT id FROM items " + clause + " " + std::to_string(count) + ";";
                check(sql, [&]
                {
                    const auto statement = parse(sql);
                    const auto &select = std::get<SelectStatement>(statement);
                    const auto &expr = clause == "LIMIT" ? select.limit : select.offset;
                    const auto *number = dynamic_cast<const NumberExpr *>(expr.get());
                    require(number && std::holds_alternative<int64_t>(number->value) &&
                                std::get<int64_t>(number->value) == count, "Count was not preserved as BIGINT");
                });
            }
            for (const std::string value : {"", "-1", "+1", "1.5", "'2'", "NULL", "value",
                                           "1 + 1", "(2)", "ABS(2)"})
                checkRejection(database, "SELECT id FROM items " + clause + " " + value + ";",
                               QueryErrorCode::Syntax);
            checkRejection(database, "SELECT id FROM items " + clause + " 9223372036854775808;",
                           QueryErrorCode::Numeric);
        }
        for (const std::string suffix : {
                 "ORDER", "ORDER BY", "ORDER BY id,", "ORDER BY id ASC DESC",
                 "ORDER BY id DESC ASC", "ORDER BY id NULLS", "ORDER BY id NULLS MIDDLE",
                 "ORDER BY id NULLS LAST FIRST", "ORDER BY id NULLS FIRST LAST",
                 "ORDER BY id NULLS LIMIT 1", "ORDER BY id, value DESC ASC",
                 "ORDER BY id, value NULLS", "LIMIT 1 LIMIT 2", "OFFSET 1 OFFSET 2",
                 "OFFSET 1 LIMIT 2", "LIMIT 1 ORDER BY id"})
            checkRejection(database, "SELECT id FROM items " + suffix + ";", QueryErrorCode::Syntax);
    }

    void testSelect(Database &database)
    {
        // The engine's chosen defaults are ASC NULLS FIRST and DESC NULLS LAST.
        checkQueries(database, {
            {"SELECT id FROM items ORDER BY id;", {{1}, {2}, {3}, {4}, {5}}},
            {"SELECT id FROM items ORDER BY id ASC;", {{1}, {2}, {3}, {4}, {5}}},
            {"SELECT id FROM items ORDER BY id DESC;", {{5}, {4}, {3}, {2}, {1}}},
            {"SELECT id FROM items ORDER BY department ASC, id DESC;", {{3}, {2}, {4}, {1}, {5}}},
            {"SELECT id FROM items ORDER BY value, id;", {{4}, {5}, {1}, {2}, {3}}},
            {"SELECT id FROM items ORDER BY value ASC NULLS FIRST, id;", {{4}, {5}, {1}, {2}, {3}}},
            {"SELECT id FROM items ORDER BY value ASC NULLS LAST, id;", {{1}, {2}, {3}, {4}, {5}}},
            {"SELECT id FROM items ORDER BY value DESC, id;", {{3}, {1}, {2}, {4}, {5}}},
            {"SELECT id FROM items ORDER BY value DESC NULLS FIRST, id;", {{4}, {5}, {3}, {1}, {2}}},
            {"SELECT id FROM items ORDER BY value DESC NULLS LAST, id;", {{3}, {1}, {2}, {4}, {5}}},
            {"SELECT id FROM items ORDER BY ABS(value - 15) NULLS LAST, id DESC;", {{3}, {2}, {1}, {5}, {4}}},
            {"SELECT -id AS rank FROM items ORDER BY rank;", {{-5}, {-4}, {-3}, {-2}, {-1}}},
            {"SELECT -id AS id FROM items ORDER BY id;", {{-5}, {-4}, {-3}, {-2}, {-1}}},
            {"SELECT -id AS id FROM items ORDER BY items.id;", {{-1}, {-2}, {-3}, {-4}, {-5}}},
            {"SELECT label, id FROM items ORDER BY value NULLS LAST, id;",
             {{std::string{"a"}, 1}, {std::string{"b"}, 2}, {std::string{"c"}, 3},
              {std::string{"d"}, 4}, {std::string{"e"}, 5}}},
            {"SELECT id FROM items ORDER BY label DESC;", {{5}, {4}, {3}, {2}, {1}}},
            {"SELECT id FROM items ORDER BY amount NULLS LAST, id;", {{4}, {1}, {2}, {3}, {5}}},
            {"SELECT id FROM items ORDER BY happened NULLS LAST, id;", {{4}, {1}, {2}, {3}, {5}}},
            {"SELECT id FROM items ORDER BY moment NULLS LAST, id;", {{4}, {1}, {3}, {2}, {5}}},
            {"SELECT id FROM items ORDER BY enabled DESC NULLS LAST, id;", {{2}, {3}, {1}, {4}, {5}}},
            {"SELECT i.id FROM items AS i JOIN departments AS d ON i.department = d.id "
             "ORDER BY d.label DESC, i.id;", {{2}, {3}, {5}, {1}, {4}}},
            {"SELECT value FROM items WHERE value IS NOT NULL ORDER BY value;", {{10}, {10}, {20}}},
            {"SELECT id FROM items ORDER BY id DESC LIMIT 2 OFFSET 1;", {{4}, {3}}},
            {"SELECT id FROM items ORDER BY id LIMIT 2;", {{1}, {2}}},
            {"SELECT id FROM items ORDER BY id OFFSET 2;", {{3}, {4}, {5}}},
            {"SELECT id FROM items ORDER BY id LIMIT 0;", {}},
            {"SELECT id FROM items ORDER BY id LIMIT 5 OFFSET 0;", {{1}, {2}, {3}, {4}, {5}}},
            {"SELECT id FROM items ORDER BY id LIMIT 3 OFFSET 4;", {{5}}},
            {"SELECT id FROM items ORDER BY id OFFSET 5;", {}},
            {"SELECT id FROM items ORDER BY id OFFSET 6;", {}},
            {"SELECT id FROM items ORDER BY id LIMIT 9223372036854775807;", {{1}, {2}, {3}, {4}, {5}}},
            {"SELECT id FROM items ORDER BY id OFFSET 9223372036854775807;", {}},
            {"SELECT id FROM items WHERE department = 10 ORDER BY id LIMIT 1 OFFSET 1;", {{3}}},
            {"SELECT id FROM items WHERE id < 0 ORDER BY id LIMIT 2 OFFSET 1;", {}}
        });
        // Without ORDER BY only cardinality is specified, not which rows survive.
        for (const auto &[sql, count] : std::vector<std::pair<std::string, std::size_t>>{
                 {"SELECT id FROM items LIMIT 2;", 2}, {"SELECT id FROM items LIMIT 0;", 0},
                 {"SELECT id FROM items OFFSET 2;", 3}, {"SELECT id FROM items OFFSET 5;", 0}})
            check(sql, [&] { require(database.executeSql(sql).rows.size() == count, "Incorrect row count"); });
        for (const std::string sql : {
                 "SELECT id FROM items ORDER BY missing;", "SELECT id FROM items ORDER BY 1;",
                 "SELECT id AS key, value AS key FROM items ORDER BY key;",
                 "SELECT id AS rank FROM items ORDER BY rank + 1;"})
            checkRejection(database, sql, QueryErrorCode::Validation);
    }

    void testAggregates(Database &database)
    {
        checkQueries(database, {
            {"SELECT id FROM items GROUP BY id ORDER BY id DESC LIMIT 2 OFFSET 1;", {{4}, {3}}},
            {"SELECT id FROM items GROUP BY id ORDER BY id LIMIT 0;", {}},
            {"SELECT id FROM items GROUP BY id ORDER BY id OFFSET 5;", {}},
            {"SELECT department, COUNT(*) FROM items GROUP BY department ORDER BY department DESC;",
             {{30, int64_t{1}}, {20, int64_t{2}}, {10, int64_t{2}}}},
            {"SELECT department, SUM(value) AS total FROM items GROUP BY department "
             "ORDER BY total DESC NULLS LAST, department;",
             {{10, int64_t{30}}, {20, int64_t{10}}, {30, null}}},
            {"SELECT department FROM items GROUP BY department ORDER BY SUM(value) DESC NULLS LAST, department;",
             {{10}, {20}, {30}}},
            {"SELECT ABS(ABS(SUM(value))) FROM items;", {{int64_t{40}}}},
            {"SELECT department FROM items GROUP BY department HAVING ABS(SUM(value)) >= 20 "
             "ORDER BY department;", {{10}}},
            {"SELECT department FROM items GROUP BY department "
             "ORDER BY ABS(SUM(value) - 20) NULLS LAST, department DESC;", {{20}, {10}, {30}}},
            {"SELECT department, COUNT(*) FROM items GROUP BY department HAVING COUNT(*) > 1 "
             "ORDER BY department DESC LIMIT 1 OFFSET 1;", {{10, int64_t{2}}}},
            {"SELECT department FROM items GROUP BY department HAVING department <> 20 "
             "ORDER BY 100 / (department - 20), department;", {{10}, {30}}},
            {"SELECT value, COUNT(*) FROM items GROUP BY value ORDER BY value NULLS LAST;",
             {{10, int64_t{2}}, {20, int64_t{1}}, {null, int64_t{2}}}},
            {"SELECT department FROM items WHERE id < 0 GROUP BY department "
             "ORDER BY department LIMIT 2 OFFSET 1;", {}},
            {"SELECT COUNT(*) FROM items LIMIT 0;", {}},
            {"SELECT COUNT(*) FROM items OFFSET 1;", {}},
            {"SELECT COUNT(*) FROM items LIMIT 1 OFFSET 0;", {{int64_t{5}}}},
            {"SELECT COUNT(*) FROM items WHERE id < 0 LIMIT 0;", {}},
            {"SELECT COUNT(*) FROM items WHERE id < 0 LIMIT 1;", {{int64_t{0}}}},
            {"SELECT COUNT(*) FROM items HAVING FALSE LIMIT 1;", {}}
        });
        for (const std::string sql : {
                 "SELECT department FROM items GROUP BY department ORDER BY id;",
                 "SELECT department FROM items WHERE id < 0 GROUP BY department ORDER BY id;",
                 "SELECT COUNT(*) FROM items ORDER BY id;"})
            checkRejection(database, sql, QueryErrorCode::Validation);
    }

    void testBinding(const std::filesystem::path &path)
    {
        auto storage = StorageEngine::open(path);
        struct CountCase
        {
            std::string suffix;
            std::optional<int64_t> limit;
            std::optional<int64_t> offset;
        };
        for (const auto &test : std::vector<CountCase>{
                 {"", {}, {}}, {"LIMIT 0 OFFSET 0", 0, 0}, {"OFFSET 2", {}, 2},
                 {"LIMIT 2147483648 OFFSET 9223372036854775807", 2147483648,
                  std::numeric_limits<int64_t>::max()}})
        {
            const auto sql = "SELECT id FROM items " + test.suffix + ";";
            check(sql, [&]
            {
                QueryValidator validator{storage};
                const auto query = validator.validate(parse(sql));
                const auto &select = std::get<BoundSelect>(query);
                require(select.limit == test.limit && select.offset == test.offset,
                        "Binding lost the count or confused zero with an absent clause");
            });
        }
        for (const auto &[sql, expected] : std::vector<std::pair<std::string, Value>>{
                 {"SELECT value * 2 AS score FROM items ORDER BY score;", 8},
                 {"SELECT value AS id FROM items ORDER BY id;", 4},
                 {"SELECT value AS id FROM items ORDER BY items.id;", 17},
                 {"SELECT id FROM items ORDER BY value;", 4}})
            check(sql, [&]
            {
                QueryValidator validator{storage};
                const auto query = validator.validate(parse(sql));
                const auto &select = std::get<BoundSelect>(query);
                require(select.orderBy.size() == 1, "Binding lost the ordering expression");
                require(evaluateValue(*select.orderBy[0]->expr, Row{{17, 9, 4}}) == expected,
                        "Ordering expression resolved against the wrong columns");
            });

        check("Repeated execution of a bound ORDER BY/LIMIT/OFFSET query", [&]
        {
            QueryValidator validator{storage};
            const auto query = validator.validate(parse(
                "SELECT id FROM items GROUP BY id ORDER BY id DESC LIMIT 2 OFFSET 1;"));
            QueryExecutor executor{storage, "order_by_limit_offset"};
            for (int execution = 0; execution < 2; ++execution)
                requireRows(executor.execute(query), {{4}, {3}});
        });
    }
}

int main(int argc, char **argv) try
{
    const std::string group = argc == 1 ? "all" : argv[1];
    require(argc <= 2 && (group == "all" || group == "parser" || group == "binding" ||
                         group == "select" || group == "aggregate"), "Unknown test group");
    TestDirectory directory{"db-order-by-limit-offset"};
    const auto path = directory.path / "db";
    {
        auto database = Database::create(path, "order_by_limit_offset");
        database.executeSql("CREATE TABLE items (id INT, department INT, value INT, label TEXT, "
                            "amount DECIMAL, happened DATE, moment DATETIMEOFFSET, enabled BOOLEAN);");
        database.executeSql("INSERT INTO items VALUES "
                            "(3, 10, 20, 'c', 2.50, '2024-01-03', '2024-01-01 02:00:00+02:00', TRUE), "
                            "(1, 20, 10, 'a', 1.20, '2024-01-01', '2024-01-01 00:00:00+00:00', FALSE), "
                            "(5, 30, NULL, 'e', NULL, NULL, NULL, NULL), "
                            "(2, 10, 10, 'b', 1.2, '2024-01-02', '2024-01-01 01:00:00+00:00', TRUE), "
                            "(4, 20, NULL, 'd', -1.0, '2023-12-31', '2023-12-31 23:00:00+00:00', FALSE);");
        database.executeSql("CREATE TABLE departments (id INT, label TEXT);");
        database.executeSql("INSERT INTO departments VALUES (10, 'z'), (20, 'a'), (30, 'm');");
        if (group == "all" || group == "parser") testParser(database);
        if (group == "all" || group == "select") testSelect(database);
        if (group == "all" || group == "aggregate") testAggregates(database);
    }
    if (group == "all" || group == "binding") testBinding(path);
    std::cout << group << ": " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
catch (const std::exception &error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
