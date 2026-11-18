#include "mateir/dfg.h"

#include <bit>
#include <map>
#include <queue>
#include <set>
#include <sstream>

namespace mate {

namespace {

int muxKeyPopcount(const BitVectorValue& bits) {
    if (bits.width() <= 64) return std::popcount(bits.lowU64());
    int count = 0;
    for (int bit = 0; bit < bits.width(); ++bit) count += bits.getBit(bit) ? 1 : 0;
    return count;
}

// Numeric order of two same-width raw patterns.
bool muxBitsLess(const BitVectorValue& a, const BitVectorValue& b) {
    if (a.width() <= 64) return a.lowU64() < b.lowU64();
    return a.toBinaryString() < b.toBinaryString();
}

} // namespace

bool muxKeyLess(const DFGMuxKey& a, const DFGMuxKey& b) {
    if (!a.value.eq(b.value)) return muxBitsLess(a.value, b.value);
    return muxBitsLess(a.mask, b.mask);
}


void validateMuxPayload(const DFGMuxPayload& payload, const DFGNode* where,
                        const std::optional<SourceLoc>& loc) {
    auto fail = [&](const std::string& what) {
        const std::string message = std::format(
            "MUX {} {}", where ? where->str() : std::string("(under construction)"), what);
        if (where) throw CompilerError(message, where);
        throw CompilerError(message, loc);
    };
    const auto& arms = payload.arms;
    const size_t dataCount = arms.size() + (payload.default_data ? 1 : 0);
    if (arms.empty() || dataCount < 2) {
        fail(std::format("has {} arms{} (expected at least one arm and two data inputs)",
                         arms.size(), payload.default_data ? " and a default" : ""));
    }
    if (arms.front().keys.empty()) fail("arm 0 has no keys");
    const int width = arms.front().keys.front().width();
    if (width <= 0) fail(std::format("has keys of invalid width {}", width));

    struct KeyRef { size_t arm; size_t key; };
    std::vector<KeyRef> refs;
    for (size_t a = 0; a < arms.size(); ++a) {
        if (arms[a].keys.empty()) fail(std::format("arm {} has no keys", a));
        for (size_t k = 0; k < arms[a].keys.size(); ++k) {
            const DFGMuxKey& key = arms[a].keys[k];
            if (key.value.width() != width || key.mask.width() != width) {
                fail(std::format("arm {} key {} is {}/{} bits wide (expected {})",
                                 a, key.str(), key.value.width(), key.mask.width(), width));
            }
            if (!key.value.bitwiseAnd(key.mask.bitwiseNot()).isZero()) {
                fail(std::format("arm {} key {} has value bits outside its mask", a, key.str()));
            }
            refs.push_back({a, k});
        }
    }
    auto keyAt = [&](const KeyRef& r) -> const DFGMuxKey& { return arms[r.arm].keys[r.key]; };
    auto overlapFail = [&](const KeyRef& x, const KeyRef& y) {
        fail(std::format("has overlapping keys: arm {} key {} and arm {} key {}",
                         x.arm, keyAt(x).str(), y.arm, keyAt(y).str()));
    };

    // Disjointness: exact keys through a hash set, each masked key against
    // every other key; (v1 ^ v2) & m1 & m2 == 0 means some value matches both.
    std::vector<size_t> masked;
    if (width <= 64) {
        const uint64_t ones = width == 64 ? ~uint64_t{0} : (uint64_t{1} << width) - 1;
        std::unordered_map<uint64_t, size_t> exact;
        exact.reserve(refs.size());
        for (size_t i = 0; i < refs.size(); ++i) {
            const DFGMuxKey& key = keyAt(refs[i]);
            if (key.mask.lowU64() != ones) {
                masked.push_back(i);
                continue;
            }
            auto [it, inserted] = exact.try_emplace(key.value.lowU64(), i);
            if (!inserted) overlapFail(refs[it->second], refs[i]);
        }
        for (size_t i : masked) {
            const uint64_t vi = keyAt(refs[i]).value.lowU64(), mi = keyAt(refs[i]).mask.lowU64();
            for (size_t j = 0; j < refs.size(); ++j) {
                if (j == i) continue;
                const uint64_t vj = keyAt(refs[j]).value.lowU64(), mj = keyAt(refs[j]).mask.lowU64();
                if (((vi ^ vj) & mi & mj) == 0) overlapFail(refs[i], refs[j]);
            }
        }
    } else {
        std::unordered_map<std::string, size_t> exact;
        for (size_t i = 0; i < refs.size(); ++i) {
            const DFGMuxKey& key = keyAt(refs[i]);
            if (!key.isExact()) {
                masked.push_back(i);
                continue;
            }
            auto [it, inserted] = exact.try_emplace(key.value.toHexString(), i);
            if (!inserted) overlapFail(refs[it->second], refs[i]);
        }
        for (size_t i : masked) {
            const DFGMuxKey& a = keyAt(refs[i]);
            for (size_t j = 0; j < refs.size(); ++j) {
                if (j == i) continue;
                const DFGMuxKey& b = keyAt(refs[j]);
                if (a.value.bitwiseXor(b.value).bitwiseAnd(a.mask).bitwiseAnd(b.mask).isZero()) {
                    overlapFail(refs[i], refs[j]);
                }
            }
        }
    }

    // Coverage: with disjoint keys, sum of 2^(w - popcount(mask)) is exact.
    if (payload.default_data) return;
    if (width <= 63) {
        uint64_t covered = 0;
        for (const KeyRef& r : refs) covered += uint64_t{1} << (width - muxKeyPopcount(keyAt(r).mask));
        if (covered != uint64_t{1} << width) {
            fail(std::format("has no default and its keys cover {} of {} selector values",
                             covered, uint64_t{1} << width));
        }
        return;
    }
    const BitVectorValue one = BitVectorValue::fromU64(1, width + 1, false);
    BitVectorValue covered = BitVectorValue::zero(width + 1, false);
    for (const KeyRef& r : refs) {
        covered = covered.add(one.shl(static_cast<uint64_t>(width - muxKeyPopcount(keyAt(r).mask))));
    }
    if (!covered.eq(one.shl(static_cast<uint64_t>(width)))) {
        fail(std::format("has no default and its keys cover 'h{} of 2^{} selector values",
                         covered.toHexString(), width));
    }
}

std::vector<DFGMuxArm> DFGNode::canonicalMuxArms() const {
    std::vector<DFGMuxArm> arms = muxPayload().arms;
    for (auto& arm : arms) std::sort(arm.keys.begin(), arm.keys.end(), muxKeyLess);
    std::sort(arms.begin(), arms.end(), [](const DFGMuxArm& a, const DFGMuxArm& b) {
        return muxKeyLess(a.keys.front(), b.keys.front());
    });
    return arms;
}

bool muxKeysOverlap(const DFGMuxKey& a, const DFGMuxKey& b) {
    if (a.width() <= 64) {
        return ((a.value.lowU64() ^ b.value.lowU64()) & a.mask.lowU64() & b.mask.lowU64()) == 0;
    }
    return a.value.bitwiseXor(b.value).bitwiseAnd(a.mask).bitwiseAnd(b.mask).isZero();
}

DFGMuxKey muxKeyIntersect(const DFGMuxKey& a, const DFGMuxKey& b) {
    if (!muxKeysOverlap(a, b)) {
        throw CompilerError(std::format("[BUG] muxKeyIntersect: keys {} and {} are disjoint",
                                        a.str(), b.str()));
    }
    return {a.value.bitwiseOr(b.value), a.mask.bitwiseOr(b.mask)};
}

// j - i over the bits b_1 < ... < b_k of D = m_i & ~m_j: piece t agrees with i
// on b_1..b_{t-1} and differs from it on b_t.
void muxKeySubtract(const DFGMuxKey& j, const DFGMuxKey& i, std::vector<DFGMuxKey>& out) {
    if (!muxKeysOverlap(j, i)) {
        out.push_back(j);
        return;
    }
    const int width = j.width();
    const BitVectorValue d = i.mask.bitwiseAnd(j.mask.bitwiseNot());
    const BitVectorValue notVi = i.value.bitwiseNot();
    BitVectorValue prefix = BitVectorValue::zero(width, false);
    for (int bit = 0; bit < width; ++bit) {
        if (!d.getBit(bit)) continue;
        BitVectorValue bt = BitVectorValue::zero(width, false);
        bt.setBit(bit, true);
        out.push_back({j.value.bitwiseOr(i.value.bitwiseAnd(prefix)).bitwiseOr(notVi.bitwiseAnd(bt)),
                       j.mask.bitwiseOr(prefix).bitwiseOr(bt)});
        prefix.setBit(bit, true);
    }
}

BitVectorValue muxKeyValueCount(const DFGMuxKey& key) {
    const int width = key.width();
    return BitVectorValue::fromU64(1, width + 1, false)
        .shl(static_cast<uint64_t>(width - muxKeyPopcount(key.mask)));
}

DFGMuxKey muxPriorityOneHotKey(int branch, int width) {
    if (branch < 0 || branch >= width) {
        throw CompilerError(std::format("[BUG] muxPriorityOneHotKey: branch {} of {}", branch, width));
    }
    BitVectorValue value = BitVectorValue::zero(width, false);
    value.setBit(branch, true);
    BitVectorValue mask = BitVectorValue::zero(width, false);
    for (int bit = 0; bit <= branch; ++bit) mask.setBit(bit, true);
    return {value, mask};
}

DFGMuxKey muxExactOneHotKey(int branch, int width) {
    if (branch < 0 || branch >= width) {
        throw CompilerError(std::format("[BUG] muxExactOneHotKey: branch {} of {}", branch, width));
    }
    BitVectorValue value = BitVectorValue::zero(width, false);
    value.setBit(branch, true);
    return DFGMuxKey::exact(value);
}

MuxKeyClaims::MuxKeyClaims(int width, size_t budget, std::optional<SourceLoc> loc, std::string what)
    : width_(width), budget_(budget), loc_(std::move(loc)), what_(std::move(what)),
      covered_(BitVectorValue::zero(width + 1, false)) {
    if (width <= 0) throw CompilerError(std::format("[BUG] MuxKeyClaims: width {}", width));
}

void MuxKeyClaims::checkBudget(size_t pending) const {
    if (size() + pending > budget_) {
        throw CompilerError(std::format("{} needs more than {} MUX keys (resource limit)",
                                        what_, budget_), loc_);
    }
}

std::vector<DFGMuxKey> MuxKeyClaims::unclaimed(const DFGMuxKey& key) const {
    if (key.width() != width_ || key.mask.width() != width_) {
        throw CompilerError(std::format("[BUG] MuxKeyClaims: key {} is not {} bits wide",
                                        key.str(), width_), loc_);
    }
    std::vector<DFGMuxKey> pieces{key};
    if (key.isExact()) {
        if (exactValues_.contains(key.value.toHexString())) return {};
    } else {
        // Each claimed exact value lies in at most one piece; split that piece around it.
        for (const DFGMuxKey& e : exact_) {
            for (size_t p = 0; p < pieces.size(); ++p) {
                if (!muxKeysOverlap(pieces[p], e)) continue;
                std::vector<DFGMuxKey> rest;
                muxKeySubtract(pieces[p], e, rest);
                if (p + 1 != pieces.size()) pieces[p] = std::move(pieces.back());
                pieces.pop_back();
                pieces.insert(pieces.end(), rest.begin(), rest.end());
                checkBudget(pieces.size());
                break;
            }
        }
    }
    for (const DFGMuxKey& m : masked_) {
        // Pieces split off `m` are disjoint from it, so they need no second look.
        std::vector<DFGMuxKey> split;
        for (size_t p = 0; p < pieces.size();) {
            if (!muxKeysOverlap(pieces[p], m)) {
                ++p;
                continue;
            }
            muxKeySubtract(pieces[p], m, split);
            if (p + 1 != pieces.size()) pieces[p] = std::move(pieces.back());
            pieces.pop_back();
            checkBudget(pieces.size() + split.size());
        }
        pieces.insert(pieces.end(), std::make_move_iterator(split.begin()),
                      std::make_move_iterator(split.end()));
        checkBudget(pieces.size());
        if (pieces.empty()) break;
    }
    return pieces;
}

std::vector<DFGMuxKey> MuxKeyClaims::claim(const DFGMuxKey& key) {
    std::vector<DFGMuxKey> pieces = unclaimed(key);
    for (const DFGMuxKey& piece : pieces) {
        covered_ = covered_.add(muxKeyValueCount(piece));
        if (piece.isExact()) {
            exactValues_.insert(piece.value.toHexString());
            exact_.push_back(piece);
        } else {
            masked_.push_back(piece);
        }
    }
    return pieces;
}

bool MuxKeyClaims::coversAll() const {
    return covered_.eq(BitVectorValue::fromU64(1, width_ + 1, false).shl(static_cast<uint64_t>(width_)));
}

namespace {

std::string typeToJson(const Type& t) {
    std::ostringstream ss;
    ss << "{";
    const char* kind = "integer";
    if (t.kind == TypeKind::Enum) kind = "enum";
    else if (t.kind == TypeKind::Struct) kind = "struct";
    ss << "\"kind\": \"" << kind << "\", ";
    ss << "\"width\": " << t.width << ", ";
    ss << "\"signed\": " << (t.isSigned() ? "true" : "false");
    if (!t.packed_dims.empty()) {
        ss << ", \"packed_dims\": [";
        for (size_t i = 0; i < t.packed_dims.size(); ++i) {
            if (i) ss << ", ";
            ss << "{\"left\": " << t.packed_dims[i].left
               << ", \"right\": " << t.packed_dims[i].right << "}";
        }
        ss << "]";
    }
    if (!t.unpacked_dims.empty()) {
        ss << ", \"unpacked_dims\": [";
        for (size_t i = 0; i < t.unpacked_dims.size(); ++i) {
            if (i) ss << ", ";
            ss << "{\"left\": " << t.unpacked_dims[i].left
               << ", \"right\": " << t.unpacked_dims[i].right << "}";
        }
        ss << "]";
    }
    if (t.kind == TypeKind::Enum) {
        const auto& ei = t.enumInfo();
        ss << ", \"enum_type\": \"" << ei.type_name << "\"";
        ss << ", \"enum_members\": [";
        for (size_t i = 0; i < ei.members.size(); ++i) {
            if (i) ss << ", ";
            ss << "{\"name\": \"" << ei.members[i].name
               << "\", \"value\": " << ei.members[i].value.toDecimalString() << "}";
        }
        ss << "]";
    } else if (t.kind == TypeKind::Struct) {
        const auto& si = t.structInfo();
        ss << ", \"struct_type\": \"" << si.type_name << "\"";
        ss << ", \"struct_identity\": \"" << si.type_identity << "\"";
        ss << ", \"struct_fields\": [";
        for (size_t i = 0; i < si.fields.size(); ++i) {
            if (i) ss << ", ";
            ss << "{";
            ss << "\"name\": \"" << si.fields[i].name << "\", ";
            if (!si.fields[i].type) {
                ss << "\"type\": null";
            } else {
                ss << "\"type\": " << typeToJson(*si.fields[i].type);
            }
            ss << "}";
        }
        ss << "]";
    }
    ss << "}";
    return ss.str();
}

} // namespace

std::string DFG::renderDot(const std::string& graphName,
                           const std::set<const DFGNode*>& errorNodes,
                           const std::set<const DFGNode*>* filter) const {
    std::ostringstream ss;
    // Sanitize graph name: replace characters invalid in DOT identifiers
    std::string safeName = graphName;
    for (auto& c : safeName) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') {
            c = '_';
        }
    }
    ss << "digraph " << safeName << " {\n";
    ss << "  rankdir=LR;\n";
    ss << "  splines=polyline;\n";
    ss << "  node [shape=box];\n\n";

    // Build node index map
    std::map<const DFGNode*, size_t> nodeIndex;
    for (size_t i = 0; i < nodes.size(); ++i) {
        nodeIndex[nodes[i].get()] = i;
    }

    // Output nodes
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        if (filter && !filter->count(node.get())) continue;

        ss << "  n" << i << " [label=\"";

        switch (node->kind()) {
            case DFGOp::INPUT:
                ss << "INPUT\\n" << node->name;
                break;
            case DFGOp::OUTPUT:
                ss << "OUTPUT\\n" << node->name;
                break;
            case DFGOp::SIGNAL:
                ss << "SIGNAL\\n" << node->name;
                break;
            case DFGOp::CONST:
                ss << "CONST\\n";
                if (!node->name.empty()) ss << node->name << "\\n";
                ss << "'h" << node->constValue().toHexString();
                break;
            case DFGOp::X:
                ss << "X";
                if (!node->name.empty()) ss << "\\n" << node->name;
                break;
            case DFGOp::ADD: ss << "+"; break;
            case DFGOp::SUB: ss << "-"; break;
            case DFGOp::MUL: ss << "*"; break;
            case DFGOp::EQ:  ss << "=="; break;
            case DFGOp::LT:  ss << "<"; break;
            case DFGOp::LE:  ss << "<="; break;
            case DFGOp::GT:  ss << ">"; break;
            case DFGOp::GE:  ss << ">="; break;
            case DFGOp::SLT: ss << "s<"; break;
            case DFGOp::SLE: ss << "s<="; break;
            case DFGOp::SGT: ss << "s>"; break;
            case DFGOp::SGE: ss << "s>="; break;
            case DFGOp::SHL: ss << "<<"; break;
            case DFGOp::SHR: ss << ">>"; break;
            case DFGOp::ASR: ss << ">>>"; break;
            case DFGOp::MUX: ss << "MUX"; break;
            case DFGOp::SLICE: ss << "SLICE"; break;
            case DFGOp::CONCAT: ss << "CONCAT"; break;
            case DFGOp::UNARY_NEGATE: ss << "-"; break;
            case DFGOp::BITWISE_NOT: ss << "~"; break;
            case DFGOp::BITWISE_AND:  ss << "&"; break;
            case DFGOp::BITWISE_OR:   ss << "|"; break;
            case DFGOp::BITWISE_XOR:  ss << "^"; break;
            case DFGOp::BITWISE_XNOR: ss << "~^"; break;
            case DFGOp::REDUCTION_AND: ss << "&"; break;
            case DFGOp::REDUCTION_NAND: ss << "~&"; break;
            case DFGOp::REDUCTION_OR: ss << "|"; break;
            case DFGOp::REDUCTION_NOR: ss << "~|"; break;
            case DFGOp::REDUCTION_XOR: ss << "^"; break;
            case DFGOp::REDUCTION_XNOR: ss << "~^"; break;
        }

        // Append type info if available
        if (node->hasType()) {
            ss << "\\n[";
            for (const auto& dim : node->type->unpacked_dims) {
                ss << dim.size() << "x";
            }
            ss << node->type->width;
            ss << (node->type->isSigned() ? "s" : "u") << "]";
        }
        if (node->loc) {
            ss << "\\n" << node->loc->file << ":" << node->loc->line;
        }
        ss << "\"";
        if (errorNodes.count(node.get())) {
            ss << ", style=filled, fillcolor=red, fontcolor=white";
        }
        ss << "];\n";
    }

    ss << "\n";

    // Returns the label for the j-th input edge of a positional node.
    auto inputLabel = [](const DFGNode* node, size_t j) -> std::string {
        switch (node->kind()) {
            case DFGOp::MUX:
                return dfgMuxEdgeLabel(*node, j);
            case DFGOp::SLICE:
                if (j == 0) return "src";
                break;
            default:
                break;
        }
        return "";
    };

    // Output edges
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        if (filter && !filter->count(node.get())) continue;

        // One copy per node: rawInputs() rebuilds the whole input vector.
        const std::vector<DFGOutput> inputs = node->rawInputs();
        for (size_t j = 0; j < inputs.size(); ++j) {
            const auto& input = inputs[j];
            if (filter && !filter->count(input.node)) continue;
            ss << "  n" << nodeIndex.at(input.node) << " -> n" << i;
            std::string label = inputLabel(node.get(), j);
            if (input.port != 0) {
                label = label.empty()
                    ? "port " + std::to_string(input.port)
                    : label + " (port " + std::to_string(input.port) + ")";
            }
            if (!label.empty()) {
                ss << " [label=\"" << label << "\"]";
            }
            ss << ";\n";
        }
    }

    ss << "}\n";
    return ss.str();
}

std::string DFG::toDot(const std::string& graphName,
                       const std::set<const DFGNode*>& errorNodes) const {
    return renderDot(graphName, errorNodes, nullptr);
}

std::string DFG::toDotCone(const DFGNode* root,
                           const std::string& graphName) const {
    // BFS backward through fanin edges to collect the cone
    std::set<const DFGNode*> cone;
    std::queue<const DFGNode*> q;
    cone.insert(root);
    q.push(root);
    while (!q.empty()) {
        const DFGNode* curr = q.front();
        q.pop();
        for (const auto& input : curr->rawInputs()) {
            if (cone.insert(input.node).second) {
                q.push(input.node);
            }
        }
    }
    return renderDot(graphName, {}, &cone);
}

std::string DFG::renderJson(int indent, const std::set<const DFGNode*>* filter) const {
    auto indentStr = [](int n) { return std::string(n * 2, ' '); };

    // Build node index map
    std::map<const DFGNode*, size_t> nodeIndex;
    for (size_t i = 0; i < nodes.size(); ++i) {
        nodeIndex[nodes[i].get()] = i;
    }

    std::ostringstream ss;
    ss << indentStr(indent) << "{\n";
    ss << indentStr(indent + 1) << "\"nodes\": [\n";

    bool firstNode = true;
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        if (filter && !filter->count(node.get())) continue;

        if (!firstNode) ss << ",\n";
        firstNode = false;

        ss << indentStr(indent + 2) << "{\n";
        ss << indentStr(indent + 3) << "\"id\": " << i << ",\n";
        ss << indentStr(indent + 3) << "\"debug_id\": " << node->debug_id << ",\n";
        ss << indentStr(indent + 3) << "\"op\": \"" << to_string(node->kind()) << "\",\n";

        // Add name if present
        if (!node->name.empty()) {
            ss << indentStr(indent + 3) << "\"name\": \"" << node->name << "\",\n";
        }
        if (!node->instance_path.empty()) {
            ss << indentStr(indent + 3) << "\"instance_path\": \"" << node->instance_path << "\",\n";
        }
        const std::string full_name = node->debugName();
        if (!full_name.empty()) {
            ss << indentStr(indent + 3) << "\"full_name\": \"" << full_name << "\",\n";
        }
        // Add data field based on variant type
        if (node->kind() == DFGOp::CONST) {
            // Integer when the value fits int64 (as it always did); wider
            // constants are a "'h<hex>" string.
            const BitVectorValue value = node->constValue();
            bool fits = true;
            for (int bit = 64; bit < value.width(); ++bit) fits = fits && !value.getBit(bit);
            if (fits) {
                ss << indentStr(indent + 3) << "\"value\": "
                   << value.toInt64("DFG json value") << ",\n";
            } else {
                ss << indentStr(indent + 3) << "\"value\": \"'h" << value.toHexString()
                   << "\",\n";
            }
        }
        // Add type info if available
        if (node->hasType()) {
            ss << indentStr(indent + 3) << "\"type\": " << typeToJson(*node->type) << ",\n";
        }

        // Add source location if available
        if (node->loc) {
            ss << indentStr(indent + 3) << "\"loc\": \"" << node->loc->str() << "\",\n";
        }

        if (node->kind() == DFGOp::MUX) {
            // One key list per arm, keys as "'h<value>" or "'h<value>/'h<mask>".
            ss << indentStr(indent + 3) << "\"mux_arms\": [";
            for (size_t a = 0; a < node->muxArmCount(); ++a) {
                if (a > 0) ss << ", ";
                ss << "[";
                const auto& keys = node->muxArmKeys(a);
                for (size_t k = 0; k < keys.size(); ++k) {
                    if (k > 0) ss << ", ";
                    ss << "\"" << keys[k].str() << "\"";
                }
                ss << "]";
            }
            ss << "],\n";
            ss << indentStr(indent + 3) << "\"mux_has_default\": "
               << (node->muxDefault() ? "true" : "false") << ",\n";
        }

        if (node->kind() == DFGOp::SLICE) {
            // Contiguous ranges (the overwhelmingly common case) serialize
            // compactly; anything else dumps the full index list.
            const auto& indices = node->sliceIndices();
            if (node->sliceIsContiguous()) {
                ss << indentStr(indent + 3) << "\"slice_low\": " << indices.front()
                   << ", \"slice_high\": " << indices.back() << ",\n";
            } else {
                ss << indentStr(indent + 3) << "\"slice_indices\": [";
                for (size_t j = 0; j < indices.size(); ++j) {
                    if (j > 0) ss << ", ";
                    ss << indices[j];
                }
                ss << "],\n";
            }
        }

        // Add inputs
        ss << indentStr(indent + 3) << "\"inputs\": [";
        // One copy per node: rawInputs() rebuilds the whole input vector.
        const std::vector<DFGOutput> inputs = node->rawInputs();
        for (size_t j = 0; j < inputs.size(); ++j) {
            if (j > 0) ss << ", ";
            size_t k = nodeIndex.at(inputs[j].node);
            ss << "{"
               << "\"role\": \"" << dfgInputRole(*node, j) << "\", "
               << "\"node\": " << k << ", "
               << "\"debug_id\": " << inputs[j].node->debug_id;
            if (inputs[j].port != 0) {
                ss << ", \"port\": " << inputs[j].port;
            }
            ss << "}";
        }
        ss << "]\n";

        ss << indentStr(indent + 2) << "}";
    }

    ss << "\n" << indentStr(indent + 1) << "]\n";
    ss << indentStr(indent) << "}";
    return ss.str();
}

std::string DFG::toJson(int indent) const {
    return renderJson(indent, nullptr);
}

std::string DFG::toJsonCone(const DFGNode* root, int indent) const {
    std::set<const DFGNode*> cone;
    std::queue<const DFGNode*> q;
    cone.insert(root);
    q.push(root);
    while (!q.empty()) {
        const DFGNode* curr = q.front();
        q.pop();
        for (const auto& input : curr->rawInputs()) {
            if (cone.insert(input.node).second) {
                q.push(input.node);
            }
        }
    }
    return renderJson(indent, &cone);
}

} // namespace mate
