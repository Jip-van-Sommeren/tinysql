#pragma once

#include "db_storage.h"
#include "db_types.h"

struct SubqueryContext;

struct EvaluationContext
{
    const Row &row;
    const EvaluationContext *parent{nullptr};
    const std::vector<std::unique_ptr<BoundExpr>> *groupKeys{nullptr};
};

std::size_t groupedColumnIndex(const std::vector<std::unique_ptr<BoundExpr>> &keys, ColumnId columnIndex);

Value evaluateValue(const BoundExpr &expr, const EvaluationContext &frame, SubqueryContext *context = nullptr);
bool evaluatePredicate(const BoundExpr &expr, const EvaluationContext &frame, SubqueryContext *context = nullptr);

inline Value evaluateValue(const BoundExpr &expr, const Row &row = {})
{
    return evaluateValue(expr, EvaluationContext{row});
}

inline bool evaluatePredicate(const BoundExpr &expr, const Row &row)
{
    return evaluatePredicate(expr, EvaluationContext{row});
}
