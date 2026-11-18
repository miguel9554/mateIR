// Pass-level unit tests for constant_fold.
//
// Each test builds a DFG directly, runs the pass, and checks the result with
// no slang or Verilator involved. Two kinds of checks:
//   - explicit cases whose expected values come from SystemVerilog rules,
//     one per semantic bug the pass has had;
//   - a randomized check that folding never changes what any graph output
//     computes, under the reference semantics in mateir/dfg_eval.h.

#include "frontends/systemverilog/passes/constant_fold.h"
#include "frontends/systemverilog/passes/type_propagation.h"
#include "mateir/dfg_eval.h"

#include <bit>
#include <cstdint>
#include <exception>
#include <functional>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace mate;

namespace {

struct TestFailure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void require(bool condition, const std::string& message) {
    if (!condition) throw TestFailure(message);
}

// DFG node types are width-only; `is_signed` documents the SystemVerilog intent of the test
// (the signedness lives in the ops, e.g. slt / asr) and is not stored on the node.
DFGNode* typed(DFGNode* node, int width, bool /*is_signed*/) {
    node->type = dfgWidthType(width);
    return node;
}

DFGNode* input(DFG& graph, const std::string& name, int width, bool is_signed) {
    return typed(graph.createGraphInput("", name), width, is_signed);
}

DFGNode* constant(DFG& graph, int64_t payload, int width, bool is_signed) {
    return typed(graph.constant(payload), width, is_signed);
}

DFGNode* output(DFG& graph, const std::string& name, DFGNode* driver,
                int width, bool is_signed) {
    DFGNode* out = typed(graph.createGraphOutput("", name), width, is_signed);
    graph.connectDriver(out, DFGOutput(driver));
    return out;
}

DFGNode* output(DFG& graph, const std::string& name, DFGNode* driver) {
    return output(graph, name, driver, driver->type->width, false);
}

using InputValues = std::map<const DFGNode*, BitVectorValue>;

// Reference interpreter: evaluates `node` with dfg_eval.h semantics.
BitVectorValue evaluate(const DFGNode* node, const InputValues& inputs) {
    std::map<const DFGNode*, BitVectorValue> memo;
    std::function<BitVectorValue(const DFGNode*)> value = [&](const DFGNode* n) -> BitVectorValue {
        if (auto it = memo.find(n); it != memo.end()) return it->second;
        BitVectorValue result = n->kind() == DFGOp::INPUT
            ? inputs.at(n)
            : evaluateDFGNode(*n, value);
        memo.emplace(n, result);
        return result;
    };
    return value(node);
}

BitVectorValue u(uint64_t value, int width) { return BitVectorValue::fromU64(value, width, false); }
BitVectorValue s(int64_t value, int width) { return BitVectorValue::fromI64(value, width, true); }

std::string bits(const BitVectorValue& value) { return value.toBinaryString(); }

void requireSameValue(const BitVectorValue& actual, const BitVectorValue& expected, const std::string& what) {
    require(actual.width() == expected.width() && actual.eq(expected),
            what + ": got " + bits(actual) + ", expected " + bits(expected));
}

// Runs the pass and requires `out`'s driver to have become a CONST holding
// `expected`.
void requireFoldsTo(DFG& graph, DFGNode* out, const BitVectorValue& expected) {
    constantFold(graph);
    graph.validate();
    const DFGNode* driver = out->driver()->node;
    require(driver->kind() == DFGOp::CONST,
            std::string("expected a CONST driver, got ") + to_string(driver->kind()));
    requireSameValue(constNodeValue(*driver), expected, "folded value");
}

// Runs the pass and requires `out` to compute the same value as before it
// for every given input assignment.
void requirePreserved(DFG& graph, DFGNode* out, const std::vector<InputValues>& assignments) {
    std::vector<BitVectorValue> before;
    for (const auto& inputs : assignments) before.push_back(evaluate(out, inputs));
    constantFold(graph);
    graph.validate();
    for (size_t i = 0; i < assignments.size(); ++i) {
        requireSameValue(evaluate(out, assignments[i]), before[i],
                         "output after folding, assignment " + std::to_string(i));
    }
}

std::vector<InputValues> allValues(const DFGNode* in) {
    std::vector<InputValues> result;
    for (uint64_t v = 0; v < (uint64_t{1} << in->type->width); ++v) {
        result.push_back({{in, BitVectorValue::fromU64(v, in->type->width, in->type->isSigned())}});
    }
    return result;
}

// ---------------------------------------------------------------------------
// Explicit cases
// ---------------------------------------------------------------------------

void reductionAndOfUnsignedAllOnes() {
    // &4'hF == 1
    DFG g;
    auto* r = typed(g.reductionAnd(constant(g, 0xF, 4, false)), 1, false);
    requireFoldsTo(g, output(g, "y", r), u(1, 1));
}

void reductionAndNotAllOnes() {
    // &4'h7 == 0
    DFG g;
    auto* r = typed(g.reductionAnd(constant(g, 0x7, 4, false)), 1, false);
    requireFoldsTo(g, output(g, "y", r), u(0, 1));
}

void mixedSignCompareIsUnsigned() {
    // LT reads its operands as unsigned whatever their node types:
    // 4'sb1111 < 4'd2 is 15 < 2 == 0.
    DFG g;
    auto* lt = typed(g.lt(constant(g, -1, 4, true), constant(g, 2, 4, false)), 1, false);
    requireFoldsTo(g, output(g, "y", lt), u(0, 1));
}

void signedCompare() {
    // SLT: 4'sb1111 < 4'sd2 is -1 < 2 == 1
    DFG g;
    auto* lt = typed(g.slt(constant(g, -1, 4, true), constant(g, 2, 4, true)), 1, false);
    requireFoldsTo(g, output(g, "y", lt), u(1, 1));
}

void unsigned64BitCompare() {
    // 64'h8000_0000_0000_0000 < 64'd1 == 0 (unsigned)
    DFG g;
    auto* lt = typed(g.lt(constant(g, INT64_MIN, 64, false), constant(g, 1, 64, false)), 1, false);
    requireFoldsTo(g, output(g, "y", lt), u(0, 1));
}

void concatSignedPartKeepsHighBitsClear() {
    // {1'b0, 4'sb1111} == 5'b01111
    DFG g;
    auto* c = typed(g.concat(std::vector<DFGNode*>{constant(g, 0, 1, false),
                                                   constant(g, -1, 4, true)}),
                    5, false);
    requireFoldsTo(g, output(g, "y", c), u(0xF, 5));
}

void shiftByAtLeast64() {
    // 8'd1 << 70 == 0, 8'd128 >> 70 == 0, 8'sh80 >>> 70 == 8'hFF
    {
        DFG g;
        auto* sh = typed(g.shl(constant(g, 1, 8, false), constant(g, 70, 32, false)), 8, false);
        requireFoldsTo(g, output(g, "y", sh), u(0, 8));
    }
    {
        DFG g;
        auto* sh = typed(g.shr(constant(g, 128, 8, false), constant(g, 70, 32, false)), 8, false);
        requireFoldsTo(g, output(g, "y", sh), u(0, 8));
    }
    {
        DFG g;
        auto* sh = typed(g.asr(constant(g, -128, 8, true), constant(g, 70, 32, false)), 8, true);
        requireFoldsTo(g, output(g, "y", sh), s(-1, 8));
    }
}

// One single-key exact arm per code 0 .. data.size()-1 (a power of two), no default.
DFGNode* denseTable(DFG& g, DFGNode* sel, const std::vector<DFGNode*>& data) {
    int width = 0;
    while ((size_t{1} << width) < data.size()) ++width;
    std::vector<DFGMuxArm> arms;
    for (size_t code = 0; code < data.size(); ++code) {
        arms.push_back({{DFGMuxKey::exact(BitVectorValue::fromU64(code, width, false))},
                        DFGOutput(data[code])});
    }
    return g.mux(sel, std::move(arms));
}

void muxSignedConstSelector() {
    // A 2-bit signed selector holding 2'b11 picks the arm keyed 3, which is
    // what the generated switch on the selector's bits does.
    DFG g;
    std::vector<DFGNode*> arms;
    for (int i = 0; i < 4; ++i) arms.push_back(constant(g, 10 + i, 8, false));
    auto* m = typed(denseTable(g, constant(g, -1, 2, true), arms), 8, false);
    requireFoldsTo(g, output(g, "y", m), u(13, 8));
}

DFGMuxKey exactKey(uint64_t value, int width) {
    return DFGMuxKey::exact(u(value, width));
}

DFGMuxKey maskedKey(const BitVectorValue& value, const BitVectorValue& mask) {
    return {value, mask};
}

// Requires `fn` to throw a CompilerError whose message contains `needle`.
void requireCompilerError(const std::function<void()>& fn, const std::string& needle) {
    try {
        fn();
    } catch (const CompilerError& e) {
        require(std::string(e.what()).find(needle) != std::string::npos,
                std::string("unexpected error: ") + e.what());
        return;
    }
    throw TestFailure("expected a CompilerError containing '" + needle + "'");
}

void muxMaskedKeysFold() {
    // Keys (sel & 4'b0100) == 4'b0100 -> 1, (sel & 4'b0100) == 0 -> 2; together
    // they cover all 16 values, so no default.
    for (const auto& [selector, expected] : std::vector<std::pair<int64_t, uint64_t>>{{6, 1}, {11, 2}}) {
        DFG g;
        std::vector<DFGMuxArm> arms;
        arms.push_back({{maskedKey(u(4, 4), u(4, 4))}, DFGOutput(constant(g, 1, 8, false))});
        arms.push_back({{maskedKey(u(0, 4), u(4, 4))}, DFGOutput(constant(g, 2, 8, false))});
        auto* m = typed(g.mux(constant(g, selector, 4, false), std::move(arms)), 8, false);
        requireFoldsTo(g, output(g, "y", m), u(expected, 8));
    }
}

void muxWideSelectorWithDefault() {
    // A 72-bit selector: an exact key at bit 70 and a default.
    const BitVectorValue bit70 = u(1, 72).shl(70);
    for (const auto& [selector, expected] :
         std::vector<std::pair<BitVectorValue, uint64_t>>{{bit70, 7}, {u(5, 72), 9}}) {
        DFG g;
        std::vector<DFGMuxArm> arms;
        arms.push_back({{DFGMuxKey::exact(bit70)}, DFGOutput(constant(g, 7, 8, false))});
        auto* sel = typed(g.constant(selector), 72, false);
        auto* m = typed(g.mux(sel, std::move(arms), DFGOutput(constant(g, 9, 8, false))), 8, false);
        requireFoldsTo(g, output(g, "y", m), u(expected, 8));
    }
}

void muxWideMaskedCoverage() {
    // Two masked keys on bit 71 cover every 72-bit value without a default.
    const BitVectorValue bit71 = u(1, 72).shl(71);
    DFG g;
    auto* in = input(g, "s", 72, false);
    std::vector<DFGMuxArm> arms;
    arms.push_back({{maskedKey(bit71, bit71)}, DFGOutput(constant(g, 3, 8, false))});
    arms.push_back({{maskedKey(u(0, 72), bit71)}, DFGOutput(constant(g, 4, 8, false))});
    auto* m = typed(g.mux(in, std::move(arms)), 8, false);
    auto* out = output(g, "y", m);
    g.validate();
    requireSameValue(evaluate(out->driver()->node, {{in, bit71.bitwiseOr(u(9, 72))}}), u(3, 8), "bit 71 set");
    requireSameValue(evaluate(out->driver()->node, {{in, u(9, 72)}}), u(4, 8), "bit 71 clear");
}

void muxRejectsOverlappingKeys() {
    DFG g;
    auto* sel = input(g, "s", 2, false);
    auto* a = constant(g, 1, 8, false);
    auto* b = constant(g, 2, 8, false);
    // Exact 3 overlaps (sel & 2'b10) == 2'b10, across arms.
    requireCompilerError([&] {
        g.mux(sel, {{{exactKey(3, 2)}, DFGOutput(a)},
                    {{maskedKey(u(2, 2), u(2, 2))}, DFGOutput(b)}},
              DFGOutput(a));
    }, "overlapping keys");
    // The same value twice within one arm.
    requireCompilerError([&] {
        g.mux(sel, {{{exactKey(1, 2), exactKey(1, 2)}, DFGOutput(a)}}, DFGOutput(b));
    }, "overlapping keys");
}

void muxNoDefaultCoverageAtWidths() {
    // Two masked keys on the top bit cover every value without a default, at
    // the last narrow width (63) and the first wide one (64).
    for (const int w : {63, 64}) {
        const BitVectorValue top = u(1, w).shl(static_cast<uint64_t>(w - 1));
        DFG g;
        auto* in = input(g, "s", w, false);
        auto* a = constant(g, 1, 8, false);
        auto* b = constant(g, 2, 8, false);
        auto* m = typed(g.mux(in, {{{maskedKey(top, top)}, DFGOutput(a)},
                                   {{maskedKey(u(0, w), top)}, DFGOutput(b)}}), 8, false);
        g.validate();
        requireSameValue(evaluate(m, {{in, top}}), u(1, 8), "top bit set");
        requireSameValue(evaluate(m, {{in, u(5, w)}}), u(2, 8), "top bit clear");
        // Keys disjoint but covering only 3/4 of the values.
        requireCompilerError([&] {
            g.mux(in, {{{maskedKey(top, top)}, DFGOutput(a)}, {{maskedKey(u(0, w), top.bitwiseOr(u(1, w)))}, DFGOutput(b)}});
        }, "cover");
    }
}

void muxRejectsOverlappingMaskedKeys() {
    // Masked vs masked: 8'h01/8'h0F and 8'h10/8'hF0 both match 8'h11. Widths 8
    // (<= 64 path) and 72 (wide path).
    for (const int w : {8, 72}) {
        DFG g;
        auto* sel = input(g, "s", w, false);
        auto* a = constant(g, 1, 8, false);
        auto* b = constant(g, 2, 8, false);
        const BitVectorValue low = u(0x0F, w);
        const BitVectorValue high = u(0xF0, w);
        requireCompilerError([&] {
            g.mux(sel, {{{maskedKey(u(0x01, w), low)}, DFGOutput(a)},
                        {{maskedKey(u(0x10, w), high)}, DFGOutput(b)}},
                  DFGOutput(a));
        }, "overlapping keys");
        // Disjoint masked keys are accepted (differ on a shared mask bit).
        g.mux(sel, {{{maskedKey(u(0x01, w), low)}, DFGOutput(a)},
                    {{maskedKey(u(0x02, w), low)}, DFGOutput(b)}},
              DFGOutput(a));
    }
}

void muxKeyMatchRejectsWidthMismatch() {
    const DFGMuxKey key = exactKey(5, 8);
    // A wider selector with zero high bits matches as before.
    require(key.matches(u(5, 72)), "wide selector with zero high bits should match");
    require(!key.matches(u(6, 72)), "wide selector 6 should not match 5");
    // Nonzero bits above the key width are a bug, not a truncation.
    requireCompilerError([&] { key.matches(u(1, 72).shl(70).bitwiseOr(u(5, 72))); }, "[BUG]");
    requireCompilerError([&] { key.matches(u(0x105, 16)); }, "[BUG]");
}

void muxRejectsIncompleteCoverage() {
    DFG g;
    auto* sel = input(g, "s", 2, false);
    auto* a = constant(g, 1, 8, false);
    auto* b = constant(g, 2, 8, false);
    requireCompilerError([&] {
        g.mux(sel, {{{exactKey(0, 2)}, DFGOutput(a)}, {{exactKey(1, 2)}, DFGOutput(b)}});
    }, "cover 2 of 4");
    // The same keys with a default are fine.
    g.mux(sel, {{{exactKey(0, 2)}, DFGOutput(a)}, {{exactKey(1, 2)}, DFGOutput(b)}}, DFGOutput(a));
}

void muxRejectsMalformedKeys() {
    DFG g;
    auto* sel = input(g, "s", 3, false);
    auto* a = constant(g, 1, 8, false);
    auto* b = constant(g, 2, 8, false);
    requireCompilerError([&] {
        g.mux(sel, {{{maskedKey(u(3, 3), u(2, 3))}, DFGOutput(a)}}, DFGOutput(b));
    }, "outside its mask");
    requireCompilerError([&] {
        g.mux(sel, {{{exactKey(0, 3)}, DFGOutput(a)}, {{exactKey(1, 2)}, DFGOutput(b)}}, DFGOutput(a));
    }, "bits wide");
    // 2-bit keys on a 3-bit selector: caught by validate.
    auto* m = g.mux(sel, {{{exactKey(0, 2)}, DFGOutput(a)}}, DFGOutput(b));
    output(g, "y", typed(m, 8, false));
    requireCompilerError([&] { g.validate(); }, "2-bit keys for selector width 3");
}


// ---- MUX canonicalization (constant_fold) --------------------------------

// The driver MUX of `out` after folding.
const DFGNode* foldedMux(DFG& g, DFGNode* out) {
    constantFold(g);
    g.validate();
    const DFGNode* m = out->driver()->node;
    require(m->kind() == DFGOp::MUX, std::string("expected a MUX driver, got ") + to_string(m->kind()));
    return m;
}

std::string keyList(const DFGNode* m, size_t arm) {
    std::string r;
    for (const auto& k : m->muxArmKeys(arm)) r += k.str() + " ";
    return r;
}

void muxBinaryEncoding() {
    // mux(s, t, f) is arms {1 -> t}, {0 -> f}, no default, inputs [s, t, f].
    DFG g;
    auto* s = input(g, "s", 1, false);
    auto* t = input(g, "t", 8, false);
    auto* f = input(g, "f", 8, false);
    auto* m = typed(g.mux(s, t, f), 8, false);
    require(m->muxArmCount() == 2 && !m->muxDefault(), "binary mux shape");
    require(m->muxArmData(0).node == t && m->muxArmData(1).node == f, "binary mux data order");
    require(keyList(m, 0) == "'h1 " && keyList(m, 1) == "'h0 ", "binary mux keys");
    require(m->isBinaryMux(), "binary mux is binary");
    require(m->muxDataForValue(1) == t && m->muxDataForValue(0) == f, "binary mux lookup");
}

void muxCanonMergesEqualDataArms() {
    // Arms 0 and 2 share data a; arms 1 and 3 share b: two arms with sorted unions.
    DFG g;
    auto* sel = input(g, "s", 2, false);
    auto* a = input(g, "a", 8, false);
    auto* b = input(g, "b", 8, false);
    auto* m = typed(denseTable(g, sel, {a, b, a, b}), 8, false);
    auto* out = output(g, "y", m);
    const std::vector<InputValues> all = allValues(sel);
    std::vector<InputValues> assignments;
    for (auto v : all) { v[a] = u(0x11, 8); v[b] = u(0x22, 8); assignments.push_back(v); }
    std::vector<BitVectorValue> before;
    for (const auto& in : assignments) before.push_back(evaluate(out, in));
    const DFGNode* f = foldedMux(g, out);
    require(f->muxArmCount() == 2 && !f->muxDefault(), "equal-data arms merge to 2 arms");
    require(f->muxArmData(0).node == a && keyList(f, 0) == "'h0 'h2 ", "arm a keys sorted: " + keyList(f, 0));
    require(f->muxArmData(1).node == b && keyList(f, 1) == "'h1 'h3 ", "arm b keys sorted: " + keyList(f, 1));
    for (size_t i = 0; i < assignments.size(); ++i) {
        requireSameValue(evaluate(out, assignments[i]), before[i], "value after merge " + std::to_string(i));
    }
}

void muxCanonMergesMaskedKeys() {
    // Masked and exact keys of equal-data arms concatenate, sorted by (value, mask), and stay
    // disjoint (validate) and covering (no default).
    DFG g;
    auto* sel = input(g, "s", 3, false);
    auto* a = input(g, "a", 8, false);
    auto* b = input(g, "b", 8, false);
    auto* m = typed(g.mux(sel, {{{maskedKey(u(4, 3), u(4, 3))}, DFGOutput(a)},
                                {{exactKey(2, 3)}, DFGOutput(b)},
                                {{maskedKey(u(0, 3), u(6, 3))}, DFGOutput(a)},
                                {{exactKey(3, 3)}, DFGOutput(b)}}), 8, false);
    auto* out = output(g, "y", m);
    std::vector<InputValues> assignments;
    for (auto v : allValues(sel)) { v[a] = u(0x11, 8); v[b] = u(0x22, 8); assignments.push_back(v); }
    std::vector<BitVectorValue> before;
    for (const auto& in : assignments) before.push_back(evaluate(out, in));
    const DFGNode* f = foldedMux(g, out);
    require(f->muxArmCount() == 2 && !f->muxDefault(), "masked arms merge to 2 arms");
    require(f->muxArmData(0).node == a && f->muxArmKeys(0).size() == 2, "arm a has both keys");
    require(f->muxArmKeys(0)[0] == maskedKey(u(0, 3), u(6, 3)) &&
            f->muxArmKeys(0)[1] == maskedKey(u(4, 3), u(4, 3)), "arm a keys sorted: " + keyList(f, 0));
    require(f->muxArmData(1).node == b && keyList(f, 1) == "'h2 'h3 ", "arm b keys: " + keyList(f, 1));
    for (size_t i = 0; i < assignments.size(); ++i) {
        requireSameValue(evaluate(out, assignments[i]), before[i], "value after merge " + std::to_string(i));
    }
}

void muxCanonDropsArmEqualToDefault() {
    DFG g;
    auto* sel = input(g, "s", 2, false);
    auto* a = input(g, "a", 8, false);
    auto* b = input(g, "b", 8, false);
    auto* m = typed(g.mux(sel, {{{exactKey(0, 2)}, DFGOutput(a)},
                                {{exactKey(1, 2)}, DFGOutput(b)},
                                {{exactKey(2, 2)}, DFGOutput(a)}},
                          DFGOutput(b)), 8, false);
    auto* out = output(g, "y", m);
    const DFGNode* f = foldedMux(g, out);
    require(f->muxArmCount() == 1 && f->muxDefault() == b, "arm equal to the default is dropped");
    require(f->muxArmData(0).node == a && keyList(f, 0) == "'h0 'h2 ", "merged a keys: " + keyList(f, 0));
}

void muxCanonKeepsDefaultKeysCoverageWithoutPromotion() {
    // Exact coverage, no default: the largest group is NOT promoted in the IR (codegen does it).
    DFG g;
    auto* sel = input(g, "s", 2, false);
    auto* a = input(g, "a", 8, false);
    auto* b = input(g, "b", 8, false);
    auto* m = typed(denseTable(g, sel, {a, a, a, b}), 8, false);
    const DFGNode* f = foldedMux(g, output(g, "y", m));
    require(!f->muxDefault() && f->muxArmCount() == 2, "no promotion in the IR");
}

void muxCanonDoesNotMergeXArms() {
    // X is a value: distinct X nodes never merge with each other, a non-X arm, or the default.
    DFG g;
    auto* sel = input(g, "s", 2, false);
    auto* a = input(g, "a", 8, false);
    auto* x1 = typed(g.x(Type::makeInteger(8, false)), 8, false);
    auto* x2 = typed(g.x(Type::makeInteger(8, false)), 8, false);
    auto* m = typed(g.mux(sel, {{{exactKey(0, 2)}, DFGOutput(a)},
                                {{exactKey(1, 2)}, DFGOutput(x1)},
                                {{exactKey(2, 2)}, DFGOutput(x2)}},
                          DFGOutput(a)), 8, false);
    // The a arm equals the default and drops; the two X arms stay separate.
    const DFGNode* f = foldedMux(g, output(g, "y", m));
    require(f->muxArmCount() == 2 && f->muxDefault() == a, "X arms stay separate arms");
    require(f->muxArmData(0).node == x1 && f->muxArmData(1).node == x2, "X arm data untouched");
    require(keyList(f, 0) == "'h1 " && keyList(f, 1) == "'h2 ", "X arm keys untouched");
}

void muxCanonXArmNotDroppedAgainstDefault() {
    // An X arm next to a non-X default stays; an X default does not absorb a non-X arm.
    DFG g;
    auto* sel = input(g, "s", 1, false);
    auto* a = input(g, "a", 8, false);
    auto* x1 = typed(g.x(Type::makeInteger(8, false)), 8, false);
    auto* x2 = typed(g.x(Type::makeInteger(8, false)), 8, false);
    auto* m1 = typed(g.mux(sel, {{{exactKey(0, 1)}, DFGOutput(x1)}}, DFGOutput(a)), 8, false);
    auto* m2 = typed(g.mux(sel, {{{exactKey(0, 1)}, DFGOutput(a)}}, DFGOutput(x2)), 8, false);
    auto* o1 = output(g, "y1", m1);
    auto* o2 = output(g, "y2", m2);
    constantFold(g);
    g.validate();
    require(o1->driver()->node == m1 && m1->muxArmCount() == 1 && m1->muxArmData(0).node == x1,
            "X arm with non-X default is kept");
    require(o2->driver()->node == m2 && m2->muxArmCount() == 1 && m2->muxArmData(0).node == a,
            "non-X arm with X default is kept");
}

void muxCanonKeepsExistingRules() {
    // A constant selector still picks its arm; all-equal data still redirects.
    {
        DFG g;
        auto* a = input(g, "a", 8, false);
        auto* b = input(g, "b", 8, false);
        auto* out = output(g, "y", typed(denseTable(g, constant(g, 1, 1, false), {a, b}), 8, false));
        constantFold(g);
        require(out->driver()->node == b, "constant selector picks its arm");
    }
    {
        DFG g;
        auto* sel = input(g, "s", 2, false);
        auto* a = input(g, "a", 8, false);
        auto* out = output(g, "y", typed(denseTable(g, sel, {a, a, a, a}), 8, false));
        constantFold(g);
        require(out->driver()->node == a, "all-equal data redirects");
    }
}

// A random key of `width` bits: random mask, value bits only under it.
DFGMuxKey randomKey(std::mt19937_64& rng, int width) {
    const uint64_t ones = (uint64_t{1} << width) - 1;
    const uint64_t mask = rng() & ones;
    return {u(rng() & mask, width), u(mask, width)};
}

void muxKeySubtractIsExact() {
    // j - i: disjoint pieces whose union is exactly the values matching j and not i, at most
    // popcount(m_i & ~m_j) of them. Checked against every 6-bit value.
    std::mt19937_64 rng(7);
    constexpr int w = 6;
    for (int trial = 0; trial < 2000; ++trial) {
        const DFGMuxKey j = randomKey(rng, w);
        const DFGMuxKey i = randomKey(rng, w);
        std::vector<DFGMuxKey> pieces;
        muxKeySubtract(j, i, pieces);
        const uint64_t d = i.mask.lowU64() & ~j.mask.lowU64();
        require(!muxKeysOverlap(j, i) ? pieces.size() == 1
                                      : pieces.size() <= static_cast<size_t>(std::popcount(d)),
                "subtraction piece count");
        for (uint64_t v = 0; v < (uint64_t{1} << w); ++v) {
            const BitVectorValue sel = u(v, w);
            int hits = 0;
            for (const auto& piece : pieces) hits += piece.matches(sel) ? 1 : 0;
            const bool expected = j.matches(sel) && !i.matches(sel);
            require(hits == (expected ? 1 : 0),
                    "j " + j.str() + " - i " + i.str() + " at " + std::to_string(v));
        }
    }
}

void muxKeyIntersectIsExact() {
    std::mt19937_64 rng(11);
    constexpr int w = 5;
    for (int trial = 0; trial < 1000; ++trial) {
        const DFGMuxKey a = randomKey(rng, w);
        const DFGMuxKey b = randomKey(rng, w);
        bool any = false;
        for (uint64_t v = 0; v < (uint64_t{1} << w); ++v) any |= a.matches(u(v, w)) && b.matches(u(v, w));
        require(any == muxKeysOverlap(a, b), "overlap test " + a.str() + " " + b.str());
        if (!any) continue;
        const DFGMuxKey both = muxKeyIntersect(a, b);
        for (uint64_t v = 0; v < (uint64_t{1} << w); ++v) {
            const BitVectorValue sel = u(v, w);
            require(both.matches(sel) == (a.matches(sel) && b.matches(sel)), "intersection");
        }
    }
}

void muxKeyClaimsFirstMatch() {
    // Claiming keys in order gives each value to the first key that matches it, with every
    // claimed piece disjoint; coversAll is exact. Checked against every 7-bit value.
    std::mt19937_64 rng(3);
    constexpr int w = 7;
    for (int trial = 0; trial < 300; ++trial) {
        MuxKeyClaims claims(w, kMuxKeyBudget, std::nullopt, "test");
        std::vector<DFGMuxKey> keys;
        std::vector<std::vector<DFGMuxKey>> owned;
        const int count = 1 + static_cast<int>(rng() % 8);
        for (int k = 0; k < count; ++k) {
            keys.push_back(randomKey(rng, w));
            owned.push_back(claims.claim(keys.back()));
        }
        bool all = true;
        for (uint64_t v = 0; v < (uint64_t{1} << w); ++v) {
            const BitVectorValue sel = u(v, w);
            int first = -1;
            for (int k = 0; k < count && first < 0; ++k) {
                if (keys[static_cast<size_t>(k)].matches(sel)) first = k;
            }
            all &= first >= 0;
            int hits = 0;
            int owner = -1;
            for (int k = 0; k < count; ++k) {
                for (const auto& piece : owned[static_cast<size_t>(k)]) {
                    if (piece.matches(sel)) {
                        ++hits;
                        owner = k;
                    }
                }
            }
            require(hits == (first >= 0 ? 1 : 0) && owner == first,
                    "first match at " + std::to_string(v));
        }
        require(claims.coversAll() == all, "coversAll");
    }
    // An exact key already claimed, or inside a claimed masked key, claims nothing.
    MuxKeyClaims claims(4, kMuxKeyBudget, std::nullopt, "test");
    require(claims.claim(exactKey(3, 4)).size() == 1, "first exact claim");
    require(claims.claim(exactKey(3, 4)).empty(), "repeated exact claim");
    require(claims.claim(maskedKey(u(8, 4), u(8, 4))).size() == 1, "masked claim");
    require(claims.claim(exactKey(9, 4)).empty(), "exact inside masked claim");
}

void muxKeyClaimsBudget() {
    // Six items caring disjoint 8-bit fields, then a 48-bit all-wildcard key: the remainder
    // multiplies by 8 per field (8^6 pieces) and throws at the budget.
    constexpr int w = 48;
    MuxKeyClaims claims(w, kMuxKeyBudget, std::nullopt, "test case");
    for (int field = 0; field < 6; ++field) {
        claims.claim(maskedKey(u(0, w), u(uint64_t{0xff} << (8 * field), w)));
    }
    requireCompilerError([&] { claims.claim(maskedKey(u(0, w), u(0, w))); }, "MUX keys");
}

void muxOneHotKeys() {
    // Priority key i: bit i set and the bits below clear (lowest set bit wins). Exact one-hot
    // key i: only bit i set. Checked against every 5-bit value.
    constexpr int n = 5;
    for (uint64_t v = 0; v < (uint64_t{1} << n); ++v) {
        const BitVectorValue sel = u(v, n);
        for (int i = 0; i < n; ++i) {
            const bool lowest = v != 0 && std::countr_zero(v) == i;
            require(muxPriorityOneHotKey(i, n).matches(sel) == lowest, "priority one-hot");
            require(muxExactOneHotKey(i, n).matches(sel) == (v == (uint64_t{1} << i)), "exact one-hot");
        }
    }
    // Priority keys are disjoint and leave exactly the all-zero value uncovered.
    MuxKeyClaims claims(n, kMuxKeyBudget, std::nullopt, "test");
    for (int i = 0; i < n; ++i) require(claims.claim(muxPriorityOneHotKey(i, n)).size() == 1, "disjoint");
    require(!claims.coversAll(), "zero is uncovered");
    require(claims.claim(exactKey(0, n)).size() == 1 && claims.coversAll(), "zero completes coverage");
    // Wider than 64 bits.
    require(muxPriorityOneHotKey(70, 72).matches(u(1, 72).shl(70)), "wide priority one-hot");
    require(!muxExactOneHotKey(70, 72).matches(u(1, 72).shl(70).bitwiseOr(u(1, 72).shl(71))),
            "wide exact one-hot");
}

void wideResultAboveBit64Folds() {
    // 128'hFFFF_FFFF_FFFF_FFFF + 1 == 2**64: CONSTs hold any width, so the
    // ADD folds to a constant with only bit 64 set.
    DFG g;
    auto* sum = typed(g.add(constant(g, -1, 128, false), constant(g, 1, 128, false)), 128, false);
    BitVectorValue expected = BitVectorValue::zero(128, false);
    expected.setBit(64, true);
    requireFoldsTo(g, output(g, "y", sum), expected);
}

void wideResultThatFitsFolds() {
    DFG g;
    auto* sum = typed(g.add(constant(g, 5, 128, false), constant(g, 6, 128, false)), 128, false);
    requireFoldsTo(g, output(g, "y", sum), u(11, 128));
}

// Mixed-width operands violate the equal-width contract: the interpreters and
// the pass throw instead of extending.
void mulWithUnequalOperandWidthsThrows() {
    DFG g;
    auto* x = input(g, "x", 4, false);
    auto* m = typed(g.mul(x, constant(g, -1, 32, true)), 32, false);
    output(g, "y", m);
    requireCompilerError([&] { constantFold(g); }, "operand widths");
}

void addWithUnequalOperandWidthsThrows() {
    DFG g;
    auto* x = input(g, "x", 4, false);
    auto* a = typed(g.add(x, constant(g, 0, 8, false)), 8, true);
    output(g, "y", a, 16, true);
    requireCompilerError([&] { constantFold(g); }, "operand widths");
}

void unaryResultNarrowerThanOperandThrows() {
    DFG g;
    auto* x = input(g, "x", 4, false);
    auto* inner = typed(g.unaryNegate(x), 2, false);
    auto* y = output(g, "y", inner);
    requireCompilerError([&] { evaluate(y, {{x, u(3, 4)}}); }, "computes 4 bits");
}

void compareTypedWiderThanOneBitThrows() {
    DFG g;
    auto* x = input(g, "x", 4, false);
    auto* ge = typed(g.ge(x, x), 8, true);
    output(g, "y", ge);
    requireCompilerError([&] { constantFold(g); }, "does not match");
}

void wideMinusOnePayloadIsNotAllOnes() {
    // A 65-bit CONST with payload -1 holds 64 ones and a clear bit 64, so
    // multiplying by it is not a negation.
    DFG g;
    auto* x = input(g, "x", 65, false);
    auto* m = typed(g.mul(constant(g, -1, 65, false), x), 65, false);
    std::vector<InputValues> assignments;
    for (uint64_t v : {uint64_t{1}, uint64_t{2}, uint64_t{0x1234}}) {
        assignments.push_back({{x, u(v, 65)}});
    }
    requirePreserved(g, output(g, "y", m), assignments);
}

void identitiesThatAreSafeStillApply() {
    // x + 0 with matching types collapses to x.
    DFG g;
    auto* x = input(g, "x", 8, false);
    auto* a = typed(g.add(x, constant(g, 0, 8, false)), 8, false);
    auto* out = output(g, "y", a);
    constantFold(g);
    g.validate();
    require(out->driver()->node == x, "x + 0 should collapse to x");
}

// ---------------------------------------------------------------------------
// Randomized semantics preservation
// ---------------------------------------------------------------------------

constexpr int kWidths[] = {1, 2, 3, 4, 7, 8, 16, 31, 32, 33, 63, 64, 65, 100, 128};

struct RandomGraphBuilder {
    std::mt19937_64& rng;
    DFG& g;
    std::vector<DFGNode*> pool;
    std::vector<DFGNode*> inputs;

    int randomWidth() {
        return kWidths[rng() % std::size(kWidths)];
    }
    bool coin(int percent) { return static_cast<int>(rng() % 100) < percent; }

    int64_t randomPayload() {
        switch (rng() % 6) {
            case 0: return 0;
            case 1: return 1;
            case 2: return -1;
            case 3: return static_cast<int64_t>(rng() % 256);
            case 4: return static_cast<int64_t>(rng() % 80);
            default: return static_cast<int64_t>(rng());
        }
    }

    DFGNode* pick() {
        return pool[rng() % pool.size()];
    }

    // Folding needs all-CONST operands, so bias towards them.
    DFGNode* pickOperand() {
        if (coin(55)) {
            std::vector<DFGNode*> consts;
            for (auto* n : pool) if (n->kind() == DFGOp::CONST) consts.push_back(n);
            if (!consts.empty()) return consts[rng() % consts.size()];
        }
        return pick();
    }

    // A pool node of exactly `width` bits (equal-width contract), made when none exists.
    DFGNode* operandOfWidth(int width) {
        std::vector<DFGNode*> same;
        for (auto* n : pool) if (n->type->width == width) same.push_back(n);
        if (!same.empty() && coin(75)) return same[rng() % same.size()];
        DFGNode* c = constant(g, randomPayload(), width, coin(50));
        pool.push_back(c);
        return c;
    }

    // Every node is typed at build, as elaboration does; widths follow the op's contract.
    DFGNode* makeOp() {
        static constexpr DFGOp kEqualWidth[] = {
            DFGOp::ADD, DFGOp::SUB, DFGOp::MUL,
            DFGOp::BITWISE_AND, DFGOp::BITWISE_OR, DFGOp::BITWISE_XOR, DFGOp::BITWISE_XNOR,
        };
        static constexpr DFGOp kCompare[] = {
            DFGOp::EQ, DFGOp::LT, DFGOp::LE, DFGOp::GT, DFGOp::GE,
            DFGOp::SLT, DFGOp::SLE, DFGOp::SGT, DFGOp::SGE,
        };
        static constexpr DFGOp kShift[] = {DFGOp::SHL, DFGOp::SHR, DFGOp::ASR};
        static constexpr DFGOp kUnary[] = {DFGOp::UNARY_NEGATE, DFGOp::BITWISE_NOT};
        static constexpr DFGOp kReduction[] = {
            DFGOp::REDUCTION_AND, DFGOp::REDUCTION_NAND, DFGOp::REDUCTION_OR,
            DFGOp::REDUCTION_NOR, DFGOp::REDUCTION_XOR, DFGOp::REDUCTION_XNOR,
        };
        switch (rng() % 10) {
            case 0: case 1: {
                DFGOp op = kEqualWidth[rng() % std::size(kEqualWidth)];
                DFGNode* lhs = pickOperand();
                DFGNode* rhs = coin(15) ? lhs : operandOfWidth(lhs->type->width);
                return typed(g.binaryOp(op, lhs, rhs), lhs->type->width, coin(50));
            }
            case 2: {
                DFGOp op = kCompare[rng() % std::size(kCompare)];
                DFGNode* lhs = pickOperand();
                DFGNode* rhs = coin(15) ? lhs : operandOfWidth(lhs->type->width);
                return typed(g.binaryOp(op, lhs, rhs), 1, false);
            }
            case 3: {
                DFGOp op = kShift[rng() % std::size(kShift)];
                DFGNode* lhs = pickOperand();
                return typed(g.binaryOp(op, lhs, pickOperand()), lhs->type->width, coin(50));
            }
            case 4: {
                DFGOp op = kUnary[rng() % std::size(kUnary)];
                DFGNode* operand = pickOperand();
                const int width = operand->type->width;
                // Exercise -(-x) and ~(~x).
                if (coin(20)) {
                    DFGNode* inner = typed(g.unaryOp(op, operand), width, coin(50));
                    return typed(g.unaryOp(op, inner), width, coin(50));
                }
                return typed(g.unaryOp(op, operand), width, coin(50));
            }
            case 5: {
                DFGOp op = kReduction[rng() % std::size(kReduction)];
                return typed(g.unaryOp(op, pickOperand()), 1, false);
            }
            case 6: {
                DFGNode* source = pickOperand();
                const int width = source->type->width;
                const size_t count = 1 + rng() % std::min(width, 70);
                std::vector<int64_t> indices;
                const bool contiguous = coin(60) && static_cast<int>(count) <= width;
                const int64_t base = contiguous
                    ? static_cast<int64_t>(rng() % (width - count + 1)) : 0;
                for (size_t j = 0; j < count; ++j) {
                    indices.push_back(contiguous ? base + static_cast<int64_t>(j)
                                                 : static_cast<int64_t>(rng() % width));
                }
                return typed(g.slice(source, indices), static_cast<int>(count), false);
            }
            case 7: {
                std::vector<DFGNode*> parts;
                const size_t n = 2 + rng() % 2;
                int total = 0;
                for (size_t i = 0; i < n; ++i) {
                    DFGNode* part = pickOperand();
                    if (total + part->type->width > 200) break;
                    total += part->type->width;
                    parts.push_back(part);
                }
                if (parts.empty()) {
                    parts.push_back(pickOperand());
                    total = parts.front()->type->width;
                }
                return typed(g.concat(parts), total, false);
            }
            default: {
                // Exhaustive MUX over a 1-3 bit selector; every arm as wide as the MUX.
                const int selWidth = 1 + static_cast<int>(rng() % 3);
                DFGNode* selSource = pickOperand();
                std::vector<int64_t> bitsOfSel;
                for (int j = 0; j < selWidth; ++j) {
                    bitsOfSel.push_back(static_cast<int64_t>(rng() % selSource->type->width));
                }
                DFGNode* sel = typed(g.slice(selSource, bitsOfSel), selWidth, coin(30));
                DFGNode* shared = pickOperand();
                const int armWidth = shared->type->width;
                std::vector<DFGNode*> arms;
                for (int64_t code = 0; code < (int64_t{1} << selWidth); ++code) {
                    arms.push_back(coin(40) ? shared : operandOfWidth(armWidth));
                }
                return typed(denseTable(g, sel, arms), armWidth, coin(50));
            }
        }
    }

    std::vector<DFGNode*> build() {
        const int inputCount = 2 + static_cast<int>(rng() % 3);
        for (int i = 0; i < inputCount; ++i) {
            DFGNode* in = input(g, "in" + std::to_string(i), randomWidth(), coin(50));
            inputs.push_back(in);
            pool.push_back(in);
        }
        const int constCount = 2 + static_cast<int>(rng() % 4);
        for (int i = 0; i < constCount; ++i) {
            pool.push_back(constant(g, randomPayload(), randomWidth(), coin(50)));
        }
        const int opCount = 3 + static_cast<int>(rng() % 12);
        for (int i = 0; i < opCount; ++i) {
            DFGNode* node = makeOp();
            pool.push_back(node);
        }
        std::vector<DFGNode*> outputs;
        const int outputCount = 1 + static_cast<int>(rng() % 3);
        for (int i = 0; i < outputCount; ++i) {
            DFGNode* driver = pool[pool.size() - 1 - (rng() % std::min<size_t>(pool.size(), 6))];
            outputs.push_back(output(g, "out" + std::to_string(i), driver,
                                     driver->type->width, coin(50)));
        }
        return outputs;
    }
};

BitVectorValue randomValue(std::mt19937_64& rng, const Type& type) {
    BitVectorValue v = BitVectorValue::random(type.width, type.isSigned(), rng);
    // Mix in edge values: zero, all ones, only the top bit.
    switch (rng() % 5) {
        case 0: return BitVectorValue::zero(type.width, type.isSigned());
        case 1: return BitVectorValue::ones(type.width, type.isSigned());
        case 2: {
            BitVectorValue top = BitVectorValue::zero(type.width, type.isSigned());
            top.setBit(type.width - 1, true);
            return top;
        }
        default: return v;
    }
}

void randomGraphsPreserveSemantics() {
    constexpr int kGraphs = 20000;
    constexpr int kAssignments = 6;
    int foldedNodes = 0;
    for (int seed = 0; seed < kGraphs; ++seed) {
        std::mt19937_64 rng(0x5eed0000ULL + static_cast<uint64_t>(seed));
        DFG g;
        RandomGraphBuilder builder{rng, g, {}, {}};
        const auto outputs = builder.build();
        g.validate();

        std::vector<InputValues> assignments;
        for (int a = 0; a < kAssignments; ++a) {
            InputValues values;
            for (auto* in : builder.inputs) values.emplace(in, randomValue(rng, *in->type));
            assignments.push_back(std::move(values));
        }
        std::vector<std::vector<BitVectorValue>> before;
        for (const auto& values : assignments) {
            std::vector<BitVectorValue> row;
            for (auto* out : outputs) row.push_back(evaluate(out, values));
            before.push_back(std::move(row));
        }
        size_t constsBefore = 0;
        for (const auto& n : g.nodes) constsBefore += n->kind() == DFGOp::CONST;

        try {
            constantFold(g);
            g.validate();
        } catch (const std::exception& e) {
            throw TestFailure("seed " + std::to_string(seed) + ": pass threw: " + e.what());
        }

        size_t constsAfter = 0;
        for (const auto& n : g.nodes) constsAfter += n->kind() == DFGOp::CONST;
        foldedNodes += static_cast<int>(constsAfter - constsBefore);

        for (size_t a = 0; a < assignments.size(); ++a) {
            for (size_t o = 0; o < outputs.size(); ++o) {
                const BitVectorValue after = evaluate(outputs[o], assignments[a]);
                if (!after.eq(before[a][o]) || after.width() != before[a][o].width()) {
                    throw TestFailure("seed " + std::to_string(seed) + ", output " +
                                      outputs[o]->name + ": before " + bits(before[a][o]) +
                                      ", after " + bits(after));
                }
            }
        }
    }
    // Guard against a generator that silently stops exercising folding.
    require(foldedNodes > kGraphs, "random graphs folded only " +
            std::to_string(foldedNodes) + " nodes");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, void (*)()>> tests = {
        {"reduction_and_of_unsigned_all_ones", reductionAndOfUnsignedAllOnes},
        {"reduction_and_not_all_ones", reductionAndNotAllOnes},
        {"mixed_sign_compare_is_unsigned", mixedSignCompareIsUnsigned},
        {"signed_compare", signedCompare},
        {"unsigned_64bit_compare", unsigned64BitCompare},
        {"concat_signed_part_keeps_high_bits_clear", concatSignedPartKeepsHighBitsClear},
        {"shift_by_at_least_64", shiftByAtLeast64},
        {"mux_signed_const_selector", muxSignedConstSelector},
        {"mux_masked_keys_fold", muxMaskedKeysFold},
        {"mux_wide_selector_with_default", muxWideSelectorWithDefault},
        {"mux_wide_masked_coverage", muxWideMaskedCoverage},
        {"mux_rejects_overlapping_keys", muxRejectsOverlappingKeys},
        {"mux_no_default_coverage_at_widths", muxNoDefaultCoverageAtWidths},
        {"mux_rejects_overlapping_masked_keys", muxRejectsOverlappingMaskedKeys},
        {"mux_key_match_rejects_width_mismatch", muxKeyMatchRejectsWidthMismatch},
        {"mux_rejects_incomplete_coverage", muxRejectsIncompleteCoverage},
        {"mux_rejects_malformed_keys", muxRejectsMalformedKeys},
        {"mux_binary_encoding", muxBinaryEncoding},
        {"mux_canon_merges_equal_data_arms", muxCanonMergesEqualDataArms},
        {"mux_canon_merges_masked_keys", muxCanonMergesMaskedKeys},
        {"mux_canon_drops_arm_equal_to_default", muxCanonDropsArmEqualToDefault},
        {"mux_canon_no_promotion_without_default", muxCanonKeepsDefaultKeysCoverageWithoutPromotion},
        {"mux_canon_does_not_merge_x_arms", muxCanonDoesNotMergeXArms},
        {"mux_canon_x_arm_not_dropped_against_default", muxCanonXArmNotDroppedAgainstDefault},
        {"mux_canon_keeps_existing_rules", muxCanonKeepsExistingRules},
        {"mux_key_subtract_is_exact", muxKeySubtractIsExact},
        {"mux_key_intersect_is_exact", muxKeyIntersectIsExact},
        {"mux_key_claims_first_match", muxKeyClaimsFirstMatch},
        {"mux_key_claims_budget", muxKeyClaimsBudget},
        {"mux_one_hot_keys", muxOneHotKeys},
        {"wide_result_above_bit_64_folds", wideResultAboveBit64Folds},
        {"wide_result_that_fits_folds", wideResultThatFitsFolds},
        {"mul_with_unequal_operand_widths_throws", mulWithUnequalOperandWidthsThrows},
        {"add_with_unequal_operand_widths_throws", addWithUnequalOperandWidthsThrows},
        {"unary_result_narrower_than_operand_throws", unaryResultNarrowerThanOperandThrows},
        {"compare_typed_wider_than_one_bit_throws", compareTypedWiderThanOneBitThrows},
        {"wide_minus_one_payload_is_not_all_ones", wideMinusOnePayloadIsNotAllOnes},
        {"identities_that_are_safe_still_apply", identitiesThatAreSafeStillApply},
        {"random_graphs_preserve_semantics", randomGraphsPreserveSemantics},
    };
    int failures = 0;
    for (const auto& [name, fn] : tests) {
        try {
            fn();
            std::cout << "PASS " << name << "\n";
        } catch (const std::exception& e) {
            ++failures;
            std::cout << "FAIL " << name << ": " << e.what() << "\n";
        }
    }
    std::cout << (tests.size() - failures) << "/" << tests.size() << " constant_fold tests passed\n";
    return failures == 0 ? 0 : 1;
}
