#include "frontends/systemverilog/passes/flop_resolve.h"
#include "frontends/systemverilog/passes/clock_reset_demands.h"
#include "mateir/dfg.h"
#include "util/source_loc.h"

#include <algorithm>
#include <format>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace mate {

namespace {

// Return all leaf element names for a flop (expanding unpacked dimensions).
std::vector<std::string> allElements(const std::string& baseName, const Type& type) {
    std::vector<AggregateLeafBinding> plan;
    collectAggregateLeafPlan(type, baseName, {}, plan);
    std::vector<std::string> names;
    names.reserve(plan.size());
    for (const auto& leaf : plan) {
        names.push_back(leaf.name);
    }
    return names;
}

std::string inDFG(const InstancePath& instance_path) {
    std::string out;
    for (const auto& elem : instance_path.elems) {
        if (!out.empty()) out += ".";
        out += elem;
    }
    return out;
}

InstancePath childPath(InstancePath path, const std::string& instanceName) {
    path.elems.push_back(instanceName);
    return path;
}

const DFGNode* nodeForTrigger(const Module& resolved, const EventTriggerFact& trigger) {
    if (trigger.external_output) {
        const DFGNode* leaf = nullptr;
        for (const auto& child : resolved.hierarchyInstantiation) {
            if (!child.external || child.instance_name != trigger.external_output->instance_name)
                continue;
            forEachOutputNode(child, [&](const ModuleNode& output) {
                const auto& leaves = moduleNodeLeaves(output);
                if (output.name == trigger.external_output->port_name && leaves.size() == 1)
                    leaf = leaves.front();
            });
        }
        return leaf;
    }
    const auto* input = findInputNode(resolved, trigger.local_signal_name);
    return input ? scalarModuleNode(*input) : nullptr;
}

// The end of a pure SIGNAL/OUTPUT passthrough chain.
const DFGNode* stripAlias(const DFGNode* node) {
    std::set<const DFGNode*> seen;
    while (node && seen.insert(node).second &&
            (node->kind() == DFGOp::SIGNAL || node->kind() == DFGOp::OUTPUT)) {
        auto driver = node->driver();
        if (!driver || driver->port != 0 || !driver->node) break;
        node = driver->node;
    }
    return node;
}

// Whether `trigger` is the signal selecting the reset MUX `sel`, either directly
// or through a transparent alias of it (the trigger's names are resolved to the
// alias target, but the MUX may select the alias).
bool triggerSelects(const Module& resolved, const EventTriggerFact& trigger, const DFGNode* sel) {
    const DFGNode* node = nodeForTrigger(resolved, trigger);
    if (!node) return false;
    return node == sel || stripAlias(node) == stripAlias(sel);
}

// Rewrite a flop trigger's signal to what it is a transparent alias of: the
// module input (then it is that input from here on), or an external child's
// output (recorded in `external_output`). Anything else is left as written for
// the "not an input port" check to report.
EventTriggerFact resolveTriggerAlias(const Module& resolved,
                                     const InstancePath& path,
                                     EventTriggerFact trigger) {
    auto end = resolveAliasEnd(resolved, path, trigger.local_signal_name);
    if (end.local_input) trigger.local_signal_name = *end.local_input;
    else if (end.external_output) trigger.external_output = end.external_output;
    return trigger;
}

[[noreturn]] void rejectNonconstantReset(
    const std::string& flop_name,
    std::span<const FlopAssignmentFact> assignments,
    const std::optional<SourceLoc>& fallbackLoc,
    int64_t low = 0,
    int64_t high = INT64_MAX)
{
    auto loc = fallbackLoc;
    for (auto it = assignments.rbegin(); it != assignments.rend(); ++it) {
        if (it->loc && it->low <= high && low <= it->high) {
            loc = it->loc;
            break;
        }
    }
    auto subject = std::format("flop '{}'", flop_name);
    const char* verb = "is";
    if (low == high) {
        subject = std::format("bit [{}] of {}", high, subject);
    } else if (high != INT64_MAX) {
        subject = std::format("bits [{}:{}] of {}", high, low, subject);
        verb = "are";
    }
    throw CompilerError(
        std::format("{} {} not assigned a constant in its async reset branch: "
                    "no flop has an async enable", subject, verb), loc);
}

// The constant value of a reset branch (CONST, or SLICE/CONCAT of constants),
// at any width; nullopt when the branch is not constant.
std::optional<BitVectorValue> constantValueOfNode(const DFGNode* node) {
    if (node->kind() == DFGOp::CONST) {
        return node->constValue();
    }
    if (node->kind() == DFGOp::SLICE) {
        auto src = constantValueOfNode(node->sliceSource().node);
        if (!src) return std::nullopt;
        const auto& indices = node->sliceIndices();
        auto value = BitVectorValue::zero(static_cast<int>(indices.size()));
        for (size_t j = 0; j < indices.size(); ++j) {
            if (indices[j] < 0 || indices[j] >= src->width()) return std::nullopt;
            value.setBit(static_cast<int>(j), src->getBit(static_cast<int>(indices[j])));
        }
        return value;
    }
    if (node->kind() == DFGOp::CONCAT) {
        std::vector<BitVectorValue> parts;
        for (const auto& input : node->concatParts()) {
            auto part = constantValueOfNode(input.node);
            if (!part || !input.node->value_width) return std::nullopt;
            int width = input.node->width();
            if (width <= 0) return std::nullopt;
            parts.push_back(part->resized(width, false));
        }
        return BitVectorValue::concat(parts);
    }
    return std::nullopt;
}

void extract_reset_from_concat(
    DFG& graph,
    const DFGNode* dNodeDriver,
    const std::vector<EventTriggerFact>& triggers,
    const std::string& flop_name,
    std::span<const FlopAssignmentFact> assignments,
    const std::optional<SourceLoc>& assignmentLoc,
    const Module& resolved,
    EventTriggerFact& reset,
    EventTriggerFact& clock,
    std::optional<BitVectorValue>& reset_value,
    DFGNode*& functionalLogic)
{
    if (dNodeDriver->concatParts().empty()) {
        throw CompilerError(
            std::format("flop '{}' reset CONCAT has no inputs", flop_name),
            dNodeDriver->loc);
    }

    // Bits written by no reset block hold q.q instead of being a reset MUX: they
    // have no reset value (a partial reset, which is unsupported). The gap-filling
    // happens per block in elaboration, where a later block may still write the
    // bits, so the complete picture is only visible here.
    {
        std::string missing;
        int64_t high = dNodeDriver->value_width ? dNodeDriver->width() - 1 : -1;
        bool widthsKnown = high >= 0;
        for (const auto& input : dNodeDriver->concatParts()) {
            if (!input.node->value_width) { widthsKnown = false; break; }
            int64_t w = input.node->width();
            if (input.node->kind() != DFGOp::MUX) {
                if (!missing.empty()) missing += ", ";
                missing += w == 1 ? std::format("[{}]", high)
                                  : std::format("[{}:{}]", high, high - w + 1);
            }
            high -= w;
        }
        if (widthsKnown && !missing.empty()) {
            throw CompilerError(
                std::format("Flop '{}' has bits {} not written by any reset block; "
                            "partial resets are not supported", flop_name, missing),
                dNodeDriver->loc);
        }
    }

    const DFGNode* firstMux = dNodeDriver->concatParts().front().node;
    if (firstMux->kind() != DFGOp::MUX) {
        throw CompilerError(
            std::format("flop '{}' reset CONCAT input is not a MUX (op={})",
                flop_name, to_string(firstMux->kind())),
            firstMux->loc);
    }
    if (!firstMux->isBinaryMux()) {
        throw CompilerError(
            std::format("flop '{}' reset CONCAT input MUX is not binary", flop_name),
            firstMux->loc);
    }

    auto* mux_sel = firstMux->muxSelector().node;
    if (triggerSelects(resolved, triggers[0], mux_sel)) {
        reset = triggers[0];
        clock = triggers[1];
    } else if (triggerSelects(resolved, triggers[1], mux_sel)) {
        reset = triggers[1];
        clock = triggers[0];
    } else {
        throw CompilerError(std::format(
            "flop '{}' has 2 triggers but CONCAT/MUX selector '{}' matches neither trigger ('{}', '{}')",
            flop_name, mux_sel->name, triggers[0].local_signal_name,
            triggers[1].local_signal_name), dNodeDriver->loc);
    }

    std::vector<DFGNode*> functionalParts;
    functionalParts.reserve(dNodeDriver->concatParts().size());

    std::vector<BitVectorValue> resetParts;
    int64_t partWidthSum = 0;
    int64_t high = dNodeDriver->value_width ? dNodeDriver->width() - 1 : -1;

    for (const auto& input : dNodeDriver->concatParts()) {
        auto* mux = input.node;
        if (mux->kind() != DFGOp::MUX) {
            throw CompilerError(
                std::format("flop '{}' reset CONCAT contains non-MUX input (op={})",
                    flop_name, to_string(mux->kind())),
                mux->loc);
        }
        if (!mux->isBinaryMux()) {
            throw CompilerError(
                std::format("flop '{}' reset CONCAT contains non-binary MUX", flop_name),
                mux->loc);
        }
        if (mux->muxSelector().node != mux_sel) {
            throw CompilerError(
                std::format("flop '{}' reset CONCAT mixes different selectors", flop_name),
                mux->loc);
        }

        auto* resetBranch = mux->muxDataForValue(reset.edge == edge_t::POSEDGE ? 1 : 0);
        auto* functionalBranch = mux->muxDataForValue(reset.edge == edge_t::POSEDGE ? 0 : 1);
        functionalParts.push_back(functionalBranch);

        int partWidth = mux->value_width ? mux->width() : (resetBranch->value_width ? resetBranch->width() : 0);
        if (partWidth <= 0) {
            throw CompilerError(
                std::format("flop '{}' reset CONCAT contains unsupported slice width {}", flop_name, partWidth),
                mux->loc);
        }

        partWidthSum += partWidth;

        auto constValue = constantValueOfNode(resetBranch);
        if (!constValue) {
            if (high < 0) rejectNonconstantReset(flop_name, assignments, assignmentLoc);
            const int64_t low = high - partWidth + 1;
            rejectNonconstantReset(flop_name, assignments, assignmentLoc, low, high);
        }
        resetParts.push_back(constValue->resized(partWidth, false));
        high -= partWidth;
    }

    // The reset shape is recovered from D; parts that do not tile D exactly would silently
    // shift or drop reset bits.
    if (dNodeDriver->value_width && dNodeDriver->width() != partWidthSum) {
        throw CompilerError(
            std::format("flop '{}' reset CONCAT parts are {} bits wide but D is {} bits",
                        flop_name, partWidthSum, dNodeDriver->width()),
            dNodeDriver->loc);
    }

    reset_value = BitVectorValue::concat(resetParts);

    functionalLogic = functionalParts.size() == 1 ? functionalParts[0] : graph.concat(functionalParts);
    functionalLogic->value_width = dNodeDriver->value_width;
    functionalLogic->loc = dNodeDriver->loc;
}

void extract_reset(
    DFG& graph,
    const DFGNode* dNodeDriver,
    const std::vector<EventTriggerFact>& triggers,
    const std::string& flop_name,
    std::span<const FlopAssignmentFact> assignments,
    const std::optional<SourceLoc>& assignmentLoc,
    const Module& resolved,
    EventTriggerFact& reset,
    EventTriggerFact& clock,
    std::optional<BitVectorValue>& reset_value,
    DFGNode*& functionalLogic)
{
    if (dNodeDriver->kind() == DFGOp::CONCAT) {
        return extract_reset_from_concat(
            graph, dNodeDriver, triggers, flop_name, assignments, assignmentLoc, resolved,
            reset, clock, reset_value, functionalLogic);
    }

    // With 2 triggers the driver must be a reset MUX, or a CONCAT of reset MUX slices.
    if (dNodeDriver->kind() != DFGOp::MUX) {
        rejectNonconstantReset(flop_name, assignments, assignmentLoc);
    }
    if (!dNodeDriver->isBinaryMux()) {
        throw CompilerError(
            std::format("flop '{}' has 2 triggers but its .d driver MUX is not binary", flop_name),
            dNodeDriver->loc);
    }

    auto* mux_sel = dNodeDriver->muxSelector().node;
    auto* mux_true = dNodeDriver->muxDataForValue(1);
    auto* mux_else = dNodeDriver->muxDataForValue(0);
    DFGNode* expectedResetAssign;

    // Match the MUX selector to one of the triggers (the reset). Compare by node identity
    // rather than name, because after DFG inlining the trigger's INPUT node is replaced
    // by the parent's bound node (with a different name), and the input binding tracks
    // that replacement.
    if (triggerSelects(resolved, triggers[0], mux_sel)) {
        reset = triggers[0];
        clock = triggers[1];
    } else if (triggerSelects(resolved, triggers[1], mux_sel)) {
        reset = triggers[1];
        clock = triggers[0];
    } else {
        throw CompilerError(std::format(
            "flop '{}' has 2 triggers but MUX selector '{}' matches neither trigger ('{}', '{}')",
            flop_name, mux_sel->name, triggers[0].local_signal_name,
            triggers[1].local_signal_name), dNodeDriver->loc);
    }

    // Assign the expected reset and functional branches
    expectedResetAssign = reset.edge == edge_t::POSEDGE ? mux_true : mux_else;
    functionalLogic = reset.edge == edge_t::POSEDGE ? mux_else : mux_true;

    reset_value = constantValueOfNode(expectedResetAssign);
    if (!reset_value) rejectNonconstantReset(flop_name, assignments, assignmentLoc);
}

FlopInfo extractFlopClockAndReset(
    DFG& graph,
    Module& resolved,
    const std::string& flop_name,
    const std::string& instance_path,
    const InstancePath& instancePath,
    const FlopInfo& flopIn,
    ModuleDomainFacts& moduleFacts,
    DFGNode*& functionalLogic)
{
    auto flop = flopIn;
    DFGNode* dNode = nullptr;
    if (flopIn.binding.d_leaves.size() == 1 && flop_name == flopIn.name) {
        dNode = scalarFlopDNode(flopIn);
    } else {
        dNode = graph.getGraphOutput(instance_path, flop_name + ".d");
    }
    if (!dNode) {
        throw CompilerError(std::format(
            "Flop .d node not found: {}",
            instance_path.empty() ? flop_name + ".d" : instance_path + "." + flop_name + ".d"));
    }
    auto dDriver = dNode->driver();
    if (!dDriver) {
        throw CompilerError(std::format(
            "Flop must have single driver: {} has 0",
            instance_path.empty() ? flop_name : instance_path + "." + flop_name + ".d"), dNode->loc);
    }
    auto* dNodeDriver = dDriver->node;
    auto triggerIt = moduleFacts.flop_triggers.find(flopIn.name);
    if (triggerIt == moduleFacts.flop_triggers.end()) {
        throw CompilerError(std::format(
            "flop_resolve: missing trigger facts for flop '{}' in module '{}'",
            flopIn.name, resolved.name));
    }
    std::vector<EventTriggerFact> triggers;
    for (const auto& trigger : triggerIt->second.triggers)
        triggers.push_back(resolveTriggerAlias(resolved, instancePath, trigger));

    EventTriggerFact clock;
    EventTriggerFact reset;
    std::optional<BitVectorValue> reset_value;

    if (triggers.size() == 1) {
        clock = triggers[0];
        functionalLogic = dNodeDriver;
    } else if (triggers.size() == 2) {
        std::span<const FlopAssignmentFact> assignments;
        if (auto it = moduleFacts.async_flop_assignments.find(flop_name);
            it != moduleFacts.async_flop_assignments.end()) {
            assignments = it->second;
        }
        extract_reset(
            graph, dNodeDriver, triggers, flop_name, assignments, triggerIt->second.assignment_loc, resolved,
            reset, clock, reset_value, functionalLogic);
    } else {
        throw CompilerError(std::format(
            "Trigger size not supported: {}", triggers.size()), dNode->loc);
    }

    if (reset_value) {
        flop.reset_value = reset_value;
    }
    moduleFacts.flop_domains[flop_name] = FlopDomainFact{
        .flop_name = flop_name,
        .clock = clock,
        .reset = reset_value
            ? std::optional<EventTriggerFact>(reset)
            : std::nullopt,
        .reset_value = flop.reset_value,
    };
    flop.name = flop_name;
    if (!flopIn.initial_values.empty() &&
        flopIn.initial_values.size() != flopIn.binding.aggregate_leaves.size()) {
        throw CompilerError(std::format(
            "flop '{}' has {} initial values for {} leaves",
            flopIn.name, flopIn.initial_values.size(),
            flopIn.binding.aggregate_leaves.size()));
    }
    for (size_t i = 0; i < flopIn.binding.aggregate_leaves.size(); ++i) {
        const auto& leaf = flopIn.binding.aggregate_leaves[i];
        if (leaf.name == flop_name) {
            flop.type = leaf.leaf_type;
            flop.binding.aggregate_leaves = {leaf};
            if (!flopIn.initial_values.empty()) {
                flop.initial_values = {flopIn.initial_values[i]};
            }
            break;
        }
    }
    return flop;
}

// A pure passthrough of a clock/reset input — a SIGNAL/OUTPUT chain with no
// logic in between — is a clock alias (e.g. an interface member carrying the
// clock into child instances), not data logic, and is exempt from the
// clock-in-logic check. This does not weaken the check for real consumers:
// any data logic reading the alias has its own root whose traversal passes
// through the alias chain and still reaches the clock INPUT node.
static bool isClockResetAlias(const DFGNode* node,
                              const std::vector<std::string>& clocks,
                              const std::vector<std::string>& resets) {
    std::set<const DFGNode*> seen;
    const DFGNode* current = node;
    while (current && seen.insert(current).second) {
        if (current->kind() == DFGOp::INPUT) {
            return std::ranges::find(clocks, current->name) != clocks.end() ||
                   std::ranges::find(resets, current->name) != resets.end();
        }
        if (current->kind() != DFGOp::SIGNAL && current->kind() != DFGOp::OUTPUT) {
            return false;
        }
        auto driver = current->driver();
        if (!driver || driver->port != 0) return false;
        current = driver->node;
    }
    return false;
}

void check_logic_no_clock_reset(
    DFGNode* root,
    const std::string& rootName,
    const std::string& moduleName,
    const std::vector<std::string>& clocks,
    const std::vector<std::string>& resets)
{
    std::set<DFGNode*> visited;
    std::vector<DFGNode*> to_visit = {root};

    while (!to_visit.empty()) {
        DFGNode* current = to_visit.back();
        to_visit.pop_back();

        if (visited.contains(current)) {
            continue;
        }
        visited.insert(current);

        if (current->kind() == DFGOp::INPUT) {
            auto loc = current->loc ? current->loc : root->loc;
            for (const auto& clk : clocks) {
                if (current->name == clk) {
                    throw CompilerError(std::format(
                        "module '{}': logic for '{}' uses clock signal '{}'",
                        moduleName, rootName, clk), loc);
                }
            }
            for (const auto& rst : resets) {
                if (current->name == rst) {
                    throw CompilerError(std::format(
                        "module '{}': logic for '{}' uses reset signal '{}'",
                        moduleName, rootName, rst), loc);
                }
            }
        }

        DFGTraversal::forEachInput(current, [&](size_t, const DFGOutput& inp) {
            to_visit.push_back(inp.node);
        });
    }
}

} // anonymous namespace

// Forward declarations
static void resolveFlopsForModule(Module& resolved,
                                  DFG& graph,
                                  const InstancePath& instance_path,
                                  FrontendDomainFacts& domainFacts);
static void resolveFlopsRecursive(Module& module,
                                  DFG& topDFG,
                                  const InstancePath& instance_path,
                                  FrontendDomainFacts& domainFacts);

void resolveFlops(Module& module, FrontendDomainFacts& domainFacts) {
    if (!module.dfg) return;
    resolveFlopsRecursive(module, *module.dfg, {}, domainFacts);
}

static void resolveFlopsRecursive(Module& module,
                                  DFG& topDFG,
                                  const InstancePath& instance_path,
                                  FrontendDomainFacts& domainFacts) {
    // Bottom-up: resolve submodules first so their clock/reset types are tagged first
    for (auto& sub : module.hierarchyInstantiation)
        resolveFlopsRecursive(sub, topDFG, childPath(instance_path, sub.instance_name), domainFacts);
    resolveFlopsForModule(module, topDFG, instance_path, domainFacts);
}

static void resolveFlopsForModule(Module& resolved,
                                  DFG& graph,
                                  const InstancePath& instance_path,
                                  FrontendDomainFacts& domainFacts) {
    const std::string dfgInstancePath = inDFG(instance_path);
    ModuleDomainFacts& privateFacts = domainFacts.getOrCreate({instance_path, resolved.name});
    if (resolved.flops.empty()) {
        return;
    }

    // Connect flop output port nodes to their .q INPUT nodes.
    // Uses output bindings directly since after DFG inlining submodule output
    // ports may not be in the flat top DFG's outputs map (only .d nodes are adopted).
    forEachOutputNode(resolved, [&](ModuleNode& output) {
        const std::string& outName = output.name;
        if (!privateFacts.flop_triggers.contains(outName)) return;
        if (output.type.unpackedDimensions().empty()) {
            if (output.type.hasStructBase()) {
                for (DFGNode* outLeaf : moduleNodeLeaves(output)) {
                    DFGNode* qNode = graph.getGraphInput(dfgInstancePath, outLeaf->name + ".q");
                    if (qNode) graph.connectDriver(outLeaf, {qNode, 0});
                }
            } else {
                DFGNode* qNode = graph.getGraphInput(dfgInstancePath, outName + ".q");
                if (qNode) {
                    graph.connectDriver(scalarModuleNode(output), {qNode, 0});
                }
            }
        } else {
            // Walk the aggregate leaf plan (not just element suffixes) so
            // arrays of structs connect their per-field leaves.
            const auto& aggLeaves = output.binding.aggregate_leaves;
            if (!aggLeaves.empty()) {
                for (const auto& leaf : aggLeaves) {
                    DFGNode* qNode = graph.getGraphInput(dfgInstancePath, leaf.name + ".q");
                    DFGNode* outNode = leaf.leaf
                        ? leaf.leaf
                        : graph.getGraphOutput(dfgInstancePath, leaf.name);
                    if (qNode && outNode) {
                        graph.connectDriver(outNode, {qNode, 0});
                    }
                }
            } else {
                auto suffixes = unpackedIndexSuffixes(output.type);
                for (const auto& suffix : suffixes) {
                    DFGNode* qNode = graph.getGraphInput(dfgInstancePath, outName + suffix + ".q");
                    DFGNode* outNode = graph.getGraphOutput(dfgInstancePath, outName + suffix);
                    if (qNode && outNode) {
                        graph.connectDriver(outNode, {qNode, 0});
                    }
                }
            }
        }
    });

    // Extract clock/reset info and validate functional logic
    std::vector<FlopInfo> resolved_flops;
    for (const auto& flop : resolved.flops) {
        // One declaration record, shared by every leaf this flop splits into.
        const auto declaration = std::make_shared<const FlopDeclaration>(
            FlopDeclaration{.name = flop.name, .type = flop.type});
        for (const auto& name : allElements(flop.name, flop.type)) {
            DFGNode* functional_logic;
            resolved_flops.push_back(
                extractFlopClockAndReset(
                    graph, resolved, name, dfgInstancePath, instance_path, flop, privateFacts, functional_logic));
            resolved_flops.back().declaration = declaration;
            // After flop_resolve, every FlopInfo represents one physical flop leaf.
            {
                auto* dNode = graph.getGraphOutput(dfgInstancePath, name + ".d");
                auto* qNode = graph.getGraphInput(dfgInstancePath, name + ".q");
                auto leafMeta = resolved_flops.back().binding.aggregate_leaves;
                resolved_flops.back().binding = FlopBinding{
                    .aggregate_leaves = std::move(leafMeta),
                    .d_leaves = {dNode},
                    .q_leaves = {qNode},
                };
            }
            DFGNode* output = scalarFlopDNode(resolved_flops.back());

            const FlopDomainFact& flopDomain = privateFacts.flop_domains.at(name);
            const EventTriggerFact& clock = flopDomain.clock;
            const std::optional<EventTriggerFact>& reset = flopDomain.reset;

            // Helper to find exactly one signal
            auto find_unique_input = [&](const std::string& sig_name, const char* role) -> ModuleNode& {
                auto* input = findInputNode(resolved, sig_name);
                if (!input)
                    throw CompilerError(std::format(
                        "flop_resolve: flop '{}' in module '{}' references {} signal '{}' "
                        "which is not an input port",
                        name, resolved.name, role, sig_name));
                return *input;
            };

            // Validate clock/reset are input ports; final SyncType assignment happens
            // after global domain resolution in domains_propagate_and_check.
            // A clock that is a transparent alias of an input is that input (rewritten
            // above); one that ends at an external child's output is that output.
            if (!clock.external_output)
                find_unique_input(clock.local_signal_name, "clock");  // validate it's an input port
            if (reset) {
                if (reset->external_output) {
                    throw CompilerError(std::format(
                        "reset sourced from external module output '{}{}{}.{}' is not supported",
                        inDFG(instance_path), instance_path.elems.empty() ? "" : ".",
                        reset->external_output->instance_name, reset->external_output->port_name),
                        reset->loc);
                }
                find_unique_input(reset->local_signal_name, "reset");  // validate it's an input port
            }

            // Connect functional logic to the flop's .d signal
            // If there was reset, this removes the reset MUX
            graph.connectDriver(output, functional_logic);
        }
    }
    resolved.flops = resolved_flops;

    // Build clock/reset name lists from RTL trigger facts. Internal clock/reset
    // roles are inferred from flops, not from YAML port classifications.
    std::vector<std::string> clocks;
    std::vector<std::string> resets;
    for (const auto& [flopName, flopDomain] : privateFacts.flop_domains) {
        if (std::ranges::find(clocks, flopDomain.clock.local_signal_name) == clocks.end())
            clocks.push_back(flopDomain.clock.local_signal_name);
        if (flopDomain.reset &&
                std::ranges::find(resets, flopDomain.reset->local_signal_name) == resets.end()) {
            resets.push_back(flopDomain.reset->local_signal_name);
        }
    }

    // Check that module-visible logic and resolved flop functional .d logic do
    // not depend on clock/reset signals.
    forEachDrivenNode(resolved, [&](const ModuleNode& module_node) {
        const bool alias_exempt = isInternalNode(module_node);
        for (const auto& leaf : moduleNodeLeafRefs(module_node)) {
            if (!leaf.node) continue;
            // Internal clock aliases (e.g. interface members carrying the
            // clock to child instances) are exempt; module outputs are not —
            // exporting a clock as a data output remains an error.
            if (alias_exempt && isClockResetAlias(leaf.node, clocks, resets)) continue;
            check_logic_no_clock_reset(leaf.node, leaf.leaf_name, resolved.name, clocks, resets);
        }
    });
    for (const auto& flop : resolved.flops) {
        for (size_t i = 0; i < flop.binding.d_leaves.size(); ++i) {
            auto* dLeaf = flop.binding.d_leaves[i];
            if (!dLeaf) continue;
            const std::string rootName = flop.binding.d_leaves.size() == 1
                ? flop.name + ".d"
                : std::format("{}[{}].d", flop.name, i);
            check_logic_no_clock_reset(dLeaf, rootName, resolved.name, clocks, resets);
        }
    }

}


} // namespace mate
