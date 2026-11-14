#include "frontends/systemverilog/passes/dfg_inline.h"

#include <algorithm>
#include <format>
#include <functional>
#include <set>
#include <string>

namespace mate {

namespace {

void inlineModuleNode(Module& parent, ModuleInstanceBinding& binding) {
    const std::string& moduleTypeName = binding.module_type;
    const std::string& instanceName = binding.instance_name;

    auto it = std::find_if(parent.hierarchyInstantiation.begin(),
                           parent.hierarchyInstantiation.end(),
                           [&](auto& s) { return s.instance_name == instanceName; });
    if (it == parent.hierarchyInstantiation.end()) {
        throw CompilerError(std::format(
            "inlineDFGs: instance binding '{}' (type '{}') not found in hierarchyInstantiation",
            instanceName, moduleTypeName));
    }
    Module* sub = &(*it);
    if (!sub->dfg) {
        throw CompilerError(std::format(
            "inlineDFGs: DFG for instance '{}' (type '{}') has already been consumed",
            instanceName, moduleTypeName));
    }

    // Step 1: Rewire inputs — replace uses of sub INPUT nodes with parent drivers
    for (const auto& inputBinding : binding.inputs) {
        const std::string& portName = inputBinding.port_name;
        const std::string& leafName = inputBinding.leaf_name;
        DFGOutput driver = inputBinding.driver;

        // An external module's input port leaf is an OUTPUT sink, not an INPUT
        // to be rewired away: connect the parent driver straight to it so it
        // survives inlining as a boundary node.
        if (sub->external) {
            DFGNode* sink = sub->dfg->getGraphOutput("", leafName);
            if (!sink) {
                throw CompilerError(std::format(
                    "inlineDFGs: external instance '{}' (type '{}') has no boundary sink "
                    "for input port leaf '{}'", instanceName, moduleTypeName, leafName));
            }
            sub->dfg->connectDriver(sink, driver);
            continue;
        }

        DFGNode* subInputNode = sub->dfg->getGraphInput("", leafName);
        if (!subInputNode) continue;

        // Replace all uses of subInputNode in sub.dfg with the parent driver
        for (auto& node : sub->dfg->nodes) {
            node->replaceInputNode(subInputNode, driver);
        }

        // Update input binding metadata: subInputNode will be dead after
        // rewiring and removed by DCE.
        if (auto* input = findInputNode(*sub, portName); input) {
            for (auto*& leaf : input->binding.leaves) {
                if (leaf == subInputNode) leaf = driver.node;
            }
            for (auto& leaf : input->binding.aggregate_leaves) {
                if (leaf.leaf == subInputNode) leaf.leaf = driver.node;
            }
        }

        // Recursively fix input bindings in deeper descendants that were wired to
        // subInputNode during a prior inner inlining pass.
        std::function<void(Module&)> fixDescendants = [&](Module& mod) {
            forEachInputNode(mod, [&](ModuleNode& inp) {
                for (auto*& leaf : inp.binding.leaves) {
                    if (leaf == subInputNode) leaf = driver.node;
                }
                for (auto& leaf : inp.binding.aggregate_leaves) {
                    if (leaf.leaf == subInputNode) leaf.leaf = driver.node;
                }
            });
            for (auto& child : mod.hierarchyInstantiation)
                fixDescendants(child);
        };
        for (auto& child : sub->hierarchyInstantiation)
            fixDescendants(child);
    }

    // Step 2: Rewire parent-side child output placeholders to actual child outputs.
    for (const auto& outputBinding : binding.output_bindings) {
        // An external module's output port leaf is a producer-less INPUT source.
        DFGNode* subOutputNode = sub->external
            ? sub->dfg->getGraphInput("", outputBinding.leaf_name)
            : sub->dfg->getGraphOutput("", outputBinding.leaf_name);
        if (!subOutputNode) {
            if (!sub->external) continue;
            throw CompilerError(std::format(
                "inlineDFGs: external instance '{}' (type '{}') has no boundary source "
                "for output port leaf '{}'",
                instanceName, moduleTypeName, outputBinding.leaf_name));
        }
        parent.dfg->redirectConsumers(outputBinding.placeholder, DFGOutput{subOutputNode, 0});
    }

    // Step 3: Set instance_path on all sub nodes (must happen before adopt so
    // adoptGraphOutput/adoptGraphInput can compute the correct map key).
    for (auto& node : sub->dfg->nodes) {
        if (node->instance_path.empty()) {
            node->instance_path = instanceName;
        } else {
            node->instance_path = instanceName + "." + node->instance_path;
        }
    }

    // Step 4: Adopt sub .d GraphOutput and .q GraphInput nodes into the parent boundary maps.
    // Map key is computed from node->instance_path + node->name by adoptGraphOutput/adoptGraphInput.
    // Every boundary node of an external module must survive: its ports ARE the
    // model boundary. adoptGraphInput/adoptGraphOutput overwrite silently, so
    // check for a key collision explicitly rather than losing a node.
    if (sub->external) {
        sub->dfg->forEachGraphOutput([&](const std::string&, DFGNode* node) {
            if (parent.dfg->hasGraphOutput(node->instance_path, node->name)) {
                throw CompilerError(std::format(
                    "inlineDFGs: external instance '{}' boundary sink '{}.{}' collides with "
                    "an existing graph output", instanceName, node->instance_path, node->name));
            }
            parent.dfg->adoptGraphOutput(node);
        });
        sub->dfg->forEachGraphInput([&](const std::string&, DFGNode* node) {
            if (parent.dfg->hasGraphInput(node->instance_path, node->name)) {
                throw CompilerError(std::format(
                    "inlineDFGs: external instance '{}' boundary source '{}.{}' collides with "
                    "an existing graph input", instanceName, node->instance_path, node->name));
            }
            parent.dfg->adoptGraphInput(node);
        });
    } else {
        // Flop boundary nodes are identified by the flops' bindings, never by a name suffix
        // (a struct port field called "d" or "q" is an ordinary signal). Descendant modules
        // were inlined into sub's DFG already, so their flops count as sub's.
        std::set<const DFGNode*> flopD, flopQ;
        std::function<void(const Module&)> collectFlopLeaves = [&](const Module& m) {
            for (const auto& flop : m.flops) {
                flopD.insert(flop.binding.d_leaves.begin(), flop.binding.d_leaves.end());
                flopQ.insert(flop.binding.q_leaves.begin(), flop.binding.q_leaves.end());
            }
            for (const auto& child : m.hierarchyInstantiation) collectFlopLeaves(child);
        };
        collectFlopLeaves(*sub);
        sub->dfg->forEachGraphOutput([&](const std::string&, DFGNode* node) {
            if (flopD.contains(node)) parent.dfg->adoptGraphOutput(node);
        });
        sub->dfg->forEachGraphInput([&](const std::string&, DFGNode* node) {
            if (flopQ.contains(node)) parent.dfg->adoptGraphInput(node);
        });
    }

    // Step 5: Move nodes from sub.dfg to parent.dfg
    for (auto& node : sub->dfg->nodes) {
        parent.dfg->nodes.push_back(std::move(node));
    }
    sub->dfg->nodes.clear();

    // Step 6: Null sub DFG — binding pointers remain valid since the DFGNode
    // objects now live in parent.dfg->nodes.
    sub->dfg.reset();
}

} // anonymous namespace

void inlineDFGs(Module& top) {
    // Bottom-up: recurse into children first so each sub DFG is flat before we inline it
    for (auto& sub : top.hierarchyInstantiation) {
        inlineDFGs(sub);
    }

    if (!top.dfg) return;

    std::set<std::string> seenInstanceNames;
    for (const auto& child : top.hierarchyInstantiation) {
        if (!seenInstanceNames.insert(child.instance_name).second) {
            throw CompilerError(std::format(
                "inlineDFGs: duplicate child instance_name '{}' in module '{}'",
                child.instance_name, top.name));
        }
    }
    for (const auto& binding : top.instance_bindings) {
        if (!seenInstanceNames.contains(binding.instance_name)) {
            throw CompilerError(std::format(
                "inlineDFGs: instance binding '{}' has no matching child module in '{}'",
                binding.instance_name, top.name));
        }
    }

    for (auto& binding : top.instance_bindings) {
        inlineModuleNode(top, binding);
    }
    top.instance_bindings.clear();
    rebuildModuleNodeIndexRecursively(top);
}

} // namespace mate
