#include "db_sql_parser.h"
#include "db_query_exception.h"

#include <iostream>
#include <stdexcept>

namespace
{
    SelectStatement parse(const std::string &sql)
    {
        return std::get<SelectStatement>(Parser{Lexer{sql}.tokenize()}.parseStatement());
    }

    void require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }
}

int main()
try
{
    const auto select = parse(
        "SELECT (SELECT MAX(n) FROM numbers) FROM (SELECT id FROM a) AS x "
        "JOIN (SELECT id FROM b) AS y ON x.id = y.id "
        "WHERE x.id + 1 IN (SELECT id FROM c WHERE EXISTS (SELECT 1 FROM d)) "
        "AND y.id = (SELECT n FROM e ORDER BY n LIMIT 1) + 1;");
    const auto &projection = dynamic_cast<const ExprSelectItem &>(*select.selectList.at(0));
    require(projection.expr->kind() == ExprKind::ScalarSubquery, "Expected scalar projection");
    const auto &join = std::get<JoinTableRef>(select.from->value);
    const auto &left = std::get<DerivedTableRef>(join.left->value);
    const auto &right = std::get<DerivedTableRef>(join.right->value);
    require(left.alias == "x" && std::get<NamedTableRef>(left.query.from->value).name == "a" &&
            right.alias == "y" && std::get<NamedTableRef>(right.query.from->value).name == "b",
            "Incorrect derived table or alias");

    const auto &predicate = dynamic_cast<const BinaryExpr &>(*select.where);
    const auto &membership = dynamic_cast<const InSubqueryExpr &>(*predicate.left);
    require(predicate.op == BinaryOperator::And &&
            dynamic_cast<const BinaryExpr &>(*membership.operand).op == BinaryOperator::Add &&
            membership.query.where->kind() == ExprKind::ExistsSubquery, "Incorrect IN predicate");
    const auto &comparison = dynamic_cast<const BinaryExpr &>(*predicate.right);
    const auto &sum = dynamic_cast<const BinaryExpr &>(*comparison.right);
    const auto &scalar = dynamic_cast<const ScalarSubqueryExpr &>(*sum.left);
    require(comparison.op == BinaryOperator::Eq && sum.op == BinaryOperator::Add &&
            scalar.query.orderBy.size() == 1 && scalar.query.limit, "Incorrect scalar precedence");

    for (const std::string sql : {
             "SELECT id FROM a WHERE IN (SELECT id FROM b);",
             "SELECT id FROM a WHERE EXISTS (SELECT id FROM b;);",
             "SELECT id FROM a WHERE id IN (SELECT id FROM b;",
             "SELECT id FROM (SELECT id FROM a);",
             "SELECT (SELECT id FROM a); SELECT id FROM b;"})
    {
        try
        {
            parse(sql);
        }
        catch (const QueryException &error)
        {
            if (error.code() == QueryErrorCode::Syntax)
                continue;
            throw;
        }
        throw std::runtime_error("Accepted invalid SQL: " + sql);
    }
}
catch (const std::exception &error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
