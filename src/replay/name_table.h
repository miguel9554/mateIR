#pragma once

// The VCD name table of mate-replay: every declared variable of the plain layout, derived from the
// MateIR alone (scope path, name, declared range, width, value source). See src/replay/replay.md.

#include "mateir/mateir.h"

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace mate::replay {

struct TableField {
    std::string suffix;  // member path relative to the packed declaration
    size_t first = 0, count = 0;  // contiguous range in TableVar::obs
};

// One declared variable. A value source is a list of model observables, MSB first: one for a plain
// signal, several for a packed struct / packed array of structs (one vector, fields MSB first). The
// observable chosen for a leaf is that of its alias root (the IR proves the values identical), so
// names with the same root are given the same list and therefore share one VCD id.
struct TableVar {
    std::vector<std::string> scope;  // raw scope segments below the root scope
    std::string name;                // raw variable name
    uint32_t width = 0;
    std::string range;               // "[7:0]", or "" for a plain scalar
    std::vector<uint32_t> obs;       // model observable indices, MSB first (empty for a parameter)
    std::vector<TableField> fields;  // packed member paths, including aggregate members, for query
    int32_t param = -1;              // index into the model's parameter list (a constant)
    bool top_iface_port = false;     // member of an interface port of the top module (class C6)
    std::string source;              // IR name, for messages
};

struct NameTable {
    std::string root;  // the IR top module name = root scope
    std::vector<TableVar> vars;
    // Instance scopes (raw segments) of external (black-box) modules: Verilator shows their internals (class C5).
    std::vector<std::vector<std::string>> external_scopes;
    size_t leaves = 0;           // leaves resolved to an observable
    size_t alias_leaves = 0;     // of which the observable is the alias root's (or the group's), not the leaf's own
    size_t composites = 0;       // variables made of several leaves (packed struct / packed array of structs)
    // Leaves shown with their alias root's stream instead of their own: "<name>: <own stream> -> <root stream>".
    std::vector<std::string> overrides;
};

struct NameTableInputs {
    // Model observable index by full path ("<kind>:<module path>.<leaf>").
    const std::unordered_map<std::string, uint32_t>* obs_by_path = nullptr;
    // Model parameter index by module_path + '\n' + leaf_name.
    const std::unordered_map<std::string, uint32_t>* param_by_key = nullptr;
    // Stream (display class) of a model observable; used to keep an alias group inside one stream.
    std::function<uint32_t(uint32_t)> stream_of;
    std::function<std::string(uint32_t)> stream_name;  // for messages
};

// Throws CompilerError when the IR names something twice with different values, a leaf has no model
// observable, or a parameter has no model counterpart.
NameTable buildNameTable(const MateIR& ir, const NameTableInputs& in);

} // namespace mate::replay
