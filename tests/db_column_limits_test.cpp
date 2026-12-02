#include "db_database.h"
#include "db_query_exception.h"
#include "db_query_validator.h"
#include "db_test_directory.h"
#include "db_test_journal.h"

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace
{
    using Rows = std::vector<std::vector<Value>>;
    using Image = std::map<std::filesystem::path, std::vector<std::byte>>;
    const Value null = std::monostate{};
    std::size_t checks = 0;
    std::size_t failures = 0;

    void require(bool condition, const std::string &message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void check(const std::string &name, auto test)
    {
        ++checks;
        try { test(); }
        catch (const std::exception &error)
        {
            ++failures;
            std::cerr << name << '\n' << error.what() << '\n';
        }
    }

    void requireError(auto test, QueryErrorCode code)
    {
        try { test(); }
        catch (const QueryException &error)
        {
            require(error.code() == code, "Wrong error category: " + std::string{error.what()});
            return;
        }
        catch (const QueryNumericOverflow &error)
        {
            require(code == QueryErrorCode::Numeric, "Unexpected overflow: " + std::string{error.what()});
            return;
        }
        throw std::runtime_error("Expected a column limit rejection");
    }

    void requireDecimal(const Value &actual, DecimalValue expected)
    {
        const auto *decimal = std::get_if<DecimalValue>(&actual);
        require(decimal, "Expected a DECIMAL value");
        require(decimal->coefficient == expected.coefficient && decimal->scale == expected.scale,
                "Expected coefficient " + std::to_string(expected.coefficient) + " at scale " +
                    std::to_string(expected.scale) + "; got coefficient " + std::to_string(decimal->coefficient) +
                    " at scale " + std::to_string(decimal->scale));
    }

    void requireRows(const QueryResult &result, const Rows &expected)
    {
        require(result.returnsRows && result.rows.size() == expected.size(), "Incorrect result row count");
        for (std::size_t row = 0; row < expected.size(); ++row)
        {
            const auto &values = result.rows[row].values;
            require(values.size() == expected[row].size() && values.size() == result.columns.size(), "Incorrect row width");
            for (std::size_t column = 0; column < values.size(); ++column)
            {
                if (const auto *decimal = std::get_if<DecimalValue>(&expected[row][column]))
                    requireDecimal(values[column], *decimal);
                else
                    require(values[column] == expected[row][column], "Incorrect value at row " +
                                std::to_string(row) + ", column " + std::to_string(column));
            }
        }
    }

    Image files(const std::filesystem::path &root)
    {
        Image image;
        for (const auto *directory : {"tables", "indexes"})
            for (const auto &file : std::filesystem::directory_iterator(root / directory))
                image.emplace(file.path().lexically_relative(root), journal_test::readFile(file.path()));
        return image;
    }

    void requireRejectedWrite(Database &database, const std::filesystem::path &root,
                              const std::string &sql, QueryErrorCode code)
    {
        const Image before = files(root);
        requireError([&] { database.executeSql(sql); }, code);
        require(files(root) == before, "Rejected write changed table or index bytes");
        require(!std::filesystem::exists(root / "journal/journal.log"), "Rejected write left an active journal");
    }

    void testDecimal()
    {
        struct DecimalCase
        {
            std::uint8_t precision;
            std::uint8_t scale;
            Value input;
            DecimalValue expected;
        };
        const std::vector<DecimalCase> cases{
            {5, 2, DecimalValue{12344, 3}, {1234, 2}},
            {5, 2, DecimalValue{12345, 3}, {1235, 2}},
            {5, 2, DecimalValue{-12345, 3}, {-1235, 2}},
            {5, 2, DecimalValue{999994, 3}, {99999, 2}},
            {5, 2, DecimalValue{-999994, 3}, {-99999, 2}},
            {5, 2, 7, {700, 2}},
            {5, 2, std::int64_t{-7}, {-700, 2}},
            {5, 2, DecimalValue{123, 1}, {1230, 2}},
            {4, 2, DecimalValue{123400, 4}, {1234, 2}},
            {2, 2, DecimalValue{994, 3}, {99, 2}},
            {2, 2, DecimalValue{-994, 3}, {-99, 2}},
            {2, 2, DecimalValue{-4, 3}, {0, 2}},
            {1, 1, 0, {0, 1}},
            {1, 0, DecimalValue{15, 1}, {2, 0}},
            {1, 0, DecimalValue{-15, 1}, {-2, 0}},
            {3, 0, DecimalValue{9994, 1}, {999, 0}},
            {19, 0, std::numeric_limits<std::int64_t>::min(), {std::numeric_limits<std::int64_t>::min(), 0}},
            {19, 0, std::numeric_limits<std::int64_t>::max(), {std::numeric_limits<std::int64_t>::max(), 0}}
        };
        for (std::size_t i = 0; i < cases.size(); ++i)
            check("DECIMAL rounding/boundary case " + std::to_string(i), [&]
            {
                const auto &sample = cases[i];
                Column column{};
                column.name = "amount";
                column.type = DataType::Decimal;
                column.precision = sample.precision;
                column.scale = sample.scale;
                requireDecimal(QueryValidator::convertForColumn(sample.input, column), sample.expected);
            });

        struct OverflowCase { std::uint8_t precision; std::uint8_t scale; Value input; };
        const std::vector<OverflowCase> overflows{
            {5, 2, DecimalValue{123456, 2}},
            {5, 2, DecimalValue{999995, 3}},
            {5, 2, DecimalValue{-999995, 3}},
            {5, 2, 1000}, {5, 2, -1000},
            {2, 2, DecimalValue{995, 3}},
            {2, 2, DecimalValue{-995, 3}},
            {3, 0, DecimalValue{9995, 1}},
            {18, 0, std::numeric_limits<std::int64_t>::min()},
            {18, 0, std::numeric_limits<std::int64_t>::max()},
            {19, 1, std::numeric_limits<std::int64_t>::max()}
        };
        for (std::size_t i = 0; i < overflows.size(); ++i)
            check("DECIMAL precision/representation overflow case " + std::to_string(i), [&]
            {
                const auto &sample = overflows[i];
                Column column{};
                column.type = DataType::Decimal;
                column.precision = sample.precision;
                column.scale = sample.scale;
                requireError([&] { QueryValidator::convertForColumn(sample.input, column); }, QueryErrorCode::Numeric);
            });
        check("Unconstrained DECIMAL retains its value and scale", []
        {
            Column column{};
            column.type = DataType::Decimal;
            requireDecimal(QueryValidator::convertForColumn(DecimalValue{123456789, 4}, column), {123456789, 4});
        });
        check("DECIMAL NULL respects nullability", []
        {
            Column column{};
            column.type = DataType::Decimal;
            column.precision = 5;
            column.scale = 2;
            column.nullable = true;
            require(QueryValidator::convertForColumn(null, column) == null, "NULL was converted to a number");
            column.nullable = false;
            requireError([&] { QueryValidator::convertForColumn(null, column); }, QueryErrorCode::Constraint);
        });
    }

    void testText()
    {
        struct TextCase { std::string name; std::optional<std::uint32_t> limit; std::string input; bool accepted; };
        for (const auto &sample : std::vector<TextCase>{
                 {"empty text", 2, "", true}, {"below limit", 2, "a", true},
                 {"exact limit", 2, "ab", true}, {"over limit", 2, "abc", false},
                 {"trailing spaces count", 2, "ab ", false},
                 {"zero length accepts empty", 0, "", true}, {"zero length rejects nonempty", 0, "a", false},
                 {"UTF-8 exact byte limit", 2, "\xC3\xA9", true},
                 {"UTF-8 plus ASCII over limit", 2, "\xC3\xA9" "a", false},
                 {"three-byte UTF-8 over limit", 2, "\xE2\x82\xAC", false},
                 {"combining character bytes", 3, "e\xCC\x81", true},
                 {"combining character over limit", 2, "e\xCC\x81", false},
                 {"embedded NUL at limit", 4, std::string{"a\0bc", 4}, true},
                 {"embedded NUL over limit", 3, std::string{"a\0bc", 4}, false},
                 {"unconstrained text", std::nullopt, std::string(2048, 'x'), true}})
            check(sample.name, [&]
            {
                Column column{};
                column.type = DataType::Text;
                column.maxLength = sample.limit;
                if (sample.accepted)
                    require(QueryValidator::convertForColumn(sample.input, column) == Value{sample.input}, "Text was changed or truncated");
                else
                    requireError([&] { QueryValidator::convertForColumn(sample.input, column); }, QueryErrorCode::Validation);
            });
        check("Bounded text NULL respects nullability", []
        {
            Column column{};
            column.type = DataType::Text;
            column.maxLength = 0;
            column.nullable = true;
            require(QueryValidator::convertForColumn(null, column) == null, "NULL was converted to empty text");
            column.nullable = false;
            requireError([&] { QueryValidator::convertForColumn(null, column); }, QueryErrorCode::Constraint);
        });
    }

    void testWrites()
    {
        const std::vector<Value> seed{1, DecimalValue{100, 2}, std::string{"a"}};
        struct WriteCase { std::string sql; Rows expected; std::optional<QueryErrorCode> error{}; };
        const std::vector<WriteCase> cases{
            {"INSERT INTO items VALUES (2, 12.345, 'abcd');", {seed, {2, DecimalValue{1235, 2}, std::string{"abcd"}}}},
            {"INSERT INTO items (id) VALUES (2);", {seed, {2, DecimalValue{1235, 2}, std::string{"abcd"}}}},
            {"INSERT INTO items VALUES (2, NULL, NULL);", {seed, {2, null, null}}},
            {"INSERT INTO items VALUES (2, 1.234, 'ab'), (3, -1.235, 'cd');",
             {seed, {2, DecimalValue{123, 2}, std::string{"ab"}}, {3, DecimalValue{-124, 2}, std::string{"cd"}}}},
            {"INSERT INTO items VALUES (2, 2.50, 'ok'), (3, 999.995, 'bad');", {seed}, QueryErrorCode::Numeric},
            {"INSERT INTO items VALUES (2, 2.50, 'ok'), (3, 3.00, '12345');", {seed}, QueryErrorCode::Validation},
            {"INSERT INTO items VALUES (2, -999.995, 'ok');", {seed}, QueryErrorCode::Numeric},
            {"INSERT INTO items VALUES (2, 1000, 'ok');", {seed}, QueryErrorCode::Numeric},
            {"INSERT INTO items VALUES (2, 1.0, '\xC3\xA9\xC3\xA9');",
             {seed, {2, DecimalValue{100, 2}, std::string{"\xC3\xA9\xC3\xA9"}}}},
            {"INSERT INTO items VALUES (2, 1.0, '\xC3\xA9\xC3\xA9" "a');", {seed}, QueryErrorCode::Validation},
            {"UPDATE items SET amount = 12.345 WHERE id = 1;", {{1, DecimalValue{1235, 2}, std::string{"a"}}}},
            {"UPDATE items SET amount = amount + 0.235 WHERE id = 1;", {{1, DecimalValue{124, 2}, std::string{"a"}}}},
            {"UPDATE items SET label = 'abcd' WHERE id = 1;", {{1, DecimalValue{100, 2}, std::string{"abcd"}}}},
            {"UPDATE items SET amount = 999.995 WHERE id = 1;", {seed}, QueryErrorCode::Numeric},
            {"UPDATE items SET label = 'abcde' WHERE id = 1;", {seed}, QueryErrorCode::Validation}
        };
        for (const auto &sample : cases)
            check(sample.sql, [&]
            {
                TestDirectory directory{"db-column-limit-write"};
                const auto root = directory.path / "db";
                {
                    auto database = Database::create(root, "test");
                    database.executeSql("CREATE TABLE items (id INT PRIMARY KEY, "
                                        "amount DECIMAL(5, 2) DEFAULT 12.345, label VARCHAR(4) DEFAULT 'abcd');");
                    database.executeSql("INSERT INTO items VALUES (1, 1, 'a');");
                    database.executeSql("CREATE INDEX by_amount ON items (amount);");
                    database.executeSql("CREATE INDEX by_label ON items (label);");
                }
                {
                    auto database = Database::open(root, "test");
                    if (sample.error)
                        requireRejectedWrite(database, root, sample.sql, *sample.error);
                    else
                        database.executeSql(sample.sql);
                    requireRows(database.executeSql("SELECT id, amount, label FROM items ORDER BY id;"), sample.expected);
                }
                auto reopened = Database::open(root, "test");
                requireRows(reopened.executeSql("SELECT id, amount, label FROM items ORDER BY id;"), sample.expected);
            });

        for (const auto &[declaration, code] : std::vector<std::pair<std::string, QueryErrorCode>>{
                 {"amount DECIMAL(5, 2) DEFAULT 999.995", QueryErrorCode::Numeric},
                 {"label VARCHAR(4) DEFAULT 'abcde'", QueryErrorCode::Validation}})
            check("Reject oversized omitted default: " + declaration, [&]
            {
                TestDirectory directory{"db-column-limit-default"};
                const auto root = directory.path / "db";
                auto database = Database::create(root, "test");
                database.executeSql("CREATE TABLE items (id INT, " + declaration + ");");
                requireRejectedWrite(database, root, "INSERT INTO items (id) VALUES (1);", code);
                require(database.executeSql("SELECT * FROM items;").rows.empty(), "Rejected default inserted a row");
            });

        check("Rounding precedes UNIQUE checks", []
        {
            TestDirectory directory{"db-column-limit-unique"};
            const auto root = directory.path / "db";
            auto database = Database::create(root, "test");
            database.executeSql("CREATE TABLE items (amount DECIMAL(5, 2) UNIQUE);");
            requireRejectedWrite(database, root, "INSERT INTO items VALUES (12.341), (12.344);", QueryErrorCode::Constraint);
            require(database.executeSql("SELECT * FROM items;").rows.empty(), "Rounded duplicate batch partially inserted");
            database.executeSql("INSERT INTO items VALUES (12.341);");
            requireRows(database.executeSql("SELECT amount FROM items;"), {{DecimalValue{1234, 2}}});
        });
        check("UPDATE overflow rolls back every row and index", []
        {
            TestDirectory directory{"db-column-limit-update"};
            const auto root = directory.path / "db";
            auto database = Database::create(root, "test");
            database.executeSql("CREATE TABLE items (id INT PRIMARY KEY, amount DECIMAL(5, 2));");
            database.executeSql("INSERT INTO items VALUES (1, 1), (2, 999.99);");
            database.executeSql("CREATE INDEX by_amount ON items (amount);");
            requireRejectedWrite(database, root, "UPDATE items SET amount = amount + 0.005;", QueryErrorCode::Numeric);
            requireRows(database.executeSql("SELECT id, amount FROM items ORDER BY id;"),
                        {{1, DecimalValue{100, 2}}, {2, DecimalValue{99999, 2}}});
        });
        check("NUMERIC and TEXT(n) enforce the same limits", []
        {
            TestDirectory directory{"db-column-limit-aliases"};
            const auto root = directory.path / "db";
            auto database = Database::create(root, "test");
            database.executeSql("CREATE TABLE items (amount NUMERIC(5, 2), label TEXT(2));");
            database.executeSql("INSERT INTO items VALUES (12.345, '\xC3\xA9');");
            requireRows(database.executeSql("SELECT * FROM items;"), {{DecimalValue{1235, 2}, std::string{"\xC3\xA9"}}});
            requireRejectedWrite(database, root, "INSERT INTO items VALUES (999.995, 'ok');", QueryErrorCode::Numeric);
            requireRejectedWrite(database, root, "INSERT INTO items VALUES (1, '\xE2\x82\xAC');", QueryErrorCode::Validation);
        });
    }
}

int main(int argc, char **argv) try
{
    const std::string group = argc == 1 ? "all" : argv[1];
    require(argc <= 2 && (group == "all" || group == "decimal" || group == "text" || group == "writes"), "Unknown test group");
    if (group == "all" || group == "decimal") testDecimal();
    if (group == "all" || group == "text") testText();
    if (group == "all" || group == "writes") testWrites();
    std::cout << group << ": " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
catch (const std::exception &error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
