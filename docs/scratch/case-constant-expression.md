We want to add support for case with constant expressions, which are heavily
used across `tests/ibex_core/`.

An example of this construct:

```verilog
module onehot_decoder (
    input  logic [3:0] onehot_in,
    output logic [1:0] binary_out
);

    always_comb begin
        case (1'b1)
            onehot_in[0]: binary_out = 2'b00;
            onehot_in[1]: binary_out = 2'b01;
            onehot_in[2]: binary_out = 2'b10;
            onehot_in[3]: binary_out = 2'b11;
            default:      binary_out = 2'b00;
        endcase
    end

endmodule
```

On this case, the expression is constant, and we then match different variables
against it.

Before going into how to implement this at the DFG level, it is important to
note this:

We only support two "kinds" of case statement:
    * Constant expression, variable case items
    * Variable expression, constant case items
    * Checks should be added to enforce correctness in this respect (no mixed
      variable/constant case items, they correspond in constant or variable to
      their expression)

# Implementation of the feature

This construct implements a one-hot decoding. If we have a expression 1'b1 or
1'b0, and N items (excluding the default case, if present), that means, we have
a MUX with a selector of N bits (each bit being each of the selectors).

The value  of the MUX is specified for each one-hot word. Then, with the default
case, we specify the output of _all_ other cases.

# Don't care values

We are going to need support for something else at this point: *don't care
values*. A don't care allows us to leave logic under-specified, allowing for a
later synthesis step to optimize.

We are going to represent the don't care as an operation called X. This
operation has no inputs, and just drives the value we want at X.

Going to the case of the one-hot decoder implemented with constant case, we can
have a default case of 'X. This means, at the DFG level, that the values of the
selector word which _are not_ one hot, should be X.

# unique modifier

The unique modifier on the constant case, has the effect of having an implicit
"default" branch that assigns X to the output(s). If no default branch is
present, it is assumed and assigning X to all the values.

This is the _same_ behavior we should add for the already supported case with
variable expression. Currently we assigning the missing cases to the "old"
values (if present, else error). Now, if the _unique_ keyword is present, this
means "drive X" for this default missing branch.

# Simulator support

Since we have this new X operation, we need to know how to simulate it. For
simulation, we will assign a random constant value to each X. That is, they will
be constant during simulation, and their value randomized.
