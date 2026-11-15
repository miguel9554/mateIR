#include "frontends/systemverilog/elaboration/select_path.h"

#include "frontends/systemverilog/elaboration/constant_eval.h"
#include "frontends/systemverilog/elaboration/expr_build.h"

#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxKind.h"

#include <algorithm>
#include <format>

using namespace slang::syntax;

namespace mate {

static std::optional<int64_t> tryConstant(const ExpressionSyntax* expr, ResolutionContext& ctx) {
    try {
        return evaluateConstantExpr(expr, ctx.params, ctx.sm, *expr, &ctx.pkgRegistry, ctx.constScope());
    } catch (const NotConstant&) {
        return std::nullopt;
    }
}

static int64_t requireConstant(const ExpressionSyntax* expr, ResolutionContext& ctx) {
    return evaluateConstantExpr(expr, ctx.params, ctx.sm, *expr, &ctx.pkgRegistry, ctx.constScope());
}

// IEEE 1800-2023 §11.8.1: bit-select and part-select results are unsigned. Type carries one
// signedness flag for the whole packed array, so an element select cannot see a signed
// element type (§7.4.1) and is unsigned too.
static Type asUnsigned(Type type) {
    if (type.kind == TypeKind::Integer) type.metadata = IntegerInfo{false};
    return type;
}

// Fills the dynamic-index fields of `step` from the dimension being indexed.
static void setDynamicDim(SelectStep& step, const Dimension& dim) {
    step.elems = dim.size();
    step.indexLo = std::min(dim.left, dim.right);
    step.indexHi = std::max(dim.left, dim.right);
    step.indexBase = dim.right;
    step.indexDescending = dim.left >= dim.right;
    int selBits = 0;
    while ((1LL << selBits) < step.elems) ++selBits;
    step.selBits = selBits == 0 ? 1 : selBits;
}

static SelectStep resolveStep(const Type& cur, const SelectorSyntax& selector,
                              ResolutionContext& ctx, const std::optional<SourceLoc>& loc) {
    if (cur.width <= 0) {
        throw CompilerError("Select on an expression without a known width is not supported", loc);
    }
    // A type without packed dims is a plain [width-1:0] vector of bits. Integer atoms (`int`,
    // `byte`, ...) carry a placeholder [0:0] dim (type_resolve.cpp ResolveDimensions) while being
    // wider than one bit: that is a plain vector too. (`byte [0:0] x` is indistinguishable.)
    const bool atomPlaceholder = cur.kind == TypeKind::Integer && cur.packed_dims.size() == 1 &&
                                 cur.packed_dims.front().left == 0 &&
                                 cur.packed_dims.front().right == 0 && cur.width != 1;
    const bool plain = cur.packed_dims.empty() || atomPlaceholder;
    const Dimension dim = plain ? Dimension{cur.width - 1, 0} : cur.packed_dims.front();
    const int64_t stride = plain ? 1 : packedSuffixWidth(cur, 1);

    SelectStep step;
    if (selector.kind == SyntaxKind::BitSelect) {
        const auto& bitSelect = selector.as<BitSelectSyntax>();
        Type after = Type::makeInteger(1, false);
        if (!plain) {
            after = cur;
            after.width = static_cast<int>(stride);
            after.packed_dims.erase(after.packed_dims.begin());
            after = asUnsigned(after);
        }
        step.after = after;
        if (auto idx = tryConstant(bitSelect.expr, ctx)) {
            step.lowOffset = packedIndexOffsetFromLsb(dim, *idx, loc) * stride;
            step.width = stride;
        } else {
            step.kind = SelectStep::Kind::Dynamic;
            step.op = SelectOp::Element;
            step.index = bitSelect.expr;
            setDynamicDim(step, dim);
            step.stride = stride;
            step.count = 1;
        }
        return step;
    }

    const auto& rangeSelect = selector.as<RangeSelectSyntax>();
    if (selector.kind == SyntaxKind::SimpleRangeSelect) {
        const int64_t left = requireConstant(rangeSelect.left, ctx);
        const int64_t right = requireConstant(rangeSelect.right, ctx);
        const PackedSelect sel = packedStaticSelect(cur, PackedSelectKind::Range, left, right, true, loc);
        step.lowOffset = sel.lowOffset;
        step.width = sel.width;
        // A single-dimension vector range select is a part-select: flat [w-1:0].
        // A multi-dimension packed array slice keeps the selected index numbering.
        step.after = cur.packed_dims.size() <= 1
            ? Type::makeInteger(static_cast<int>(sel.width), false)
            : asUnsigned(sel.narrowed);
        return step;
    }

    const bool up = selector.kind == SyntaxKind::AscendingRangeSelect;
    const int64_t width = requireConstant(rangeSelect.right, ctx);
    if (width <= 0) throw CompilerError("Indexed part-select width must be positive", loc);
    if (auto base = tryConstant(rangeSelect.left, ctx)) {
        const PackedSelect sel = packedStaticSelect(
            cur, up ? PackedSelectKind::IndexedUp : PackedSelectKind::IndexedDown, *base, width, true, loc);
        step.lowOffset = sel.lowOffset;
        step.width = sel.width;
    } else {
        step.kind = SelectStep::Kind::Dynamic;
        step.op = up ? SelectOp::IndexedUp : SelectOp::IndexedDown;
        step.index = rangeSelect.left;
        setDynamicDim(step, dim);
        step.offsetGrows = up == step.indexDescending;
        step.stride = stride;
        step.count = width;
        step.width = width * stride;
    }
    step.after = Type::makeInteger(static_cast<int>(width * stride), false);
    return step;
}

SelectPath resolveSelectPath(const Type& baseType,
                             const std::vector<const SelectorSyntax*>& selectors,
                             ResolutionContext& ctx,
                             const std::optional<SourceLoc>& loc) {
    SelectPath path;
    const Type* cur = &baseType;
    for (const SelectorSyntax* selector : selectors) {
        path.steps.push_back(resolveStep(*cur, *selector, ctx, loc));
        cur = &path.steps.back().after;
    }
    return path;
}

}  // namespace mate
