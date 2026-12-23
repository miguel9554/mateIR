# Overview

This documents explain the _intent_ of the type propagation for our IR. WE'll go
over how the types should be defined from the HDL, and how they should be
propagated later.

# Initial types

From the HDL, we define the:

* Module Inputs
* Module Outputs
* Module Signals
* Module Flops
* Module Constants
* Submodule instances
From the point of view of the DFG, this determines inputs, outputs and some
named intermediate nodes. The inputs to the DFG are:

* Module inputs
* Module constants
* Module flops Q nodes
* Submodule instance outputs

The outputs of the DFG are:

* Module outputs
* Module flops D nodes
* Submodule instance inputs

Then, all the SIGNAL nodes are intermediate nodes of the DFG that come from
internal signals declarations.

Since all of these are defined in the HDL, we _must_ assign them their types
from the HDL. That is, no INPUT, OUTPUT or SIGNAL node can be left untyped. This
defines the initial types for the DFG. This _must_ be enforced at the type or
API level. We _must_ not have one of this nodes with an unknown type, nor we
should be able to change the node type.

# Type propagation

We have all DFG inputs, outputs and some intermediate nodes with their types
defined. Now, we need to propagate the types to the rest of the nodes. This is
defined by the operation.

Before going to the specifics of each OP and its type propagation rules, we'll
define some general rules for _assignment_. Assign is not an OP in itself, it's
what happens when we _drive_ a node with the output of another.

## Assignment

We'll define the type propagation rules for assigning a node D to a node Q.

### Allowed cases

The ResolvedTypeKind _must_ be the same. Currently we only have Integer and
Enum. That means, assign can _only_ be from enum/int to enum/int. We _cannot_
assign from enum to int, or from int to enum.

### Integer assign

When assigning from integer to integer, we have two type variables: the bit
width and the signedness.

**Signedness**

This is irrelevant, since this info is actually metadata that defines the
semantics of the arithmetic ops, but it doesen't change the bit vector value.
That is, a node being unsigned with value 0b0101 assigned to a node being
signed, results in the same value 0b01010 but interpreted as signed. So
signedness is irrelevant, we just keep the signedness of the destination node,
and if it doesen't have we propagate the signedness of the source node.

**Bit width**

The bit width of the destination node _must_ be the same. What will happen very
often is that they are not. In that case, we _must_ apply a CONCAT or SLICE op
in the middle.

If the input width Wi less than output width Wo, we need to CONCAT the input
with Wo-Wi bits. The value of those bits is either 0s if the 
