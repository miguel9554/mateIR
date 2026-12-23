# Synchronous Digital System definitions

The system we are simulating (the system modeled by the mateIR) is a Synchronous
Digital System. It has these inputs and outputs:

* I_n: the set of _all_ inputs at clock cycle n
* O_n: the set of _all_ output at clock cycle n

Apart from these, the system is characterized by a state, which is the output
value of its flops:

* Q_n: the value of _all_ flops at clock cycle n

There are two functions which completly characterize our system

* Qn = F_Q(I_(n-1), Q_(n-1))
* On = F_O(I_(n), Q_(n))

Function F_Q gives us the values of flops at clock N given inputs and flops at
previous clock.

Function F_O gives us the values of outputs at clock N given current inputs and
flops values.

# Simulator runtime

Our simulator runtime has this function:

```cpp
    void applyClockEdge(ClockId clock,
                        edge_t edge,
                        std::span<const RuntimeInputUpdate> sync_inputs);
```

This function is esentially Q_n. What's important, is that we _must_ pass it
I_(n-1). That is, the value of the inputs from the previous (current) clock
cycle.

Internally, this function holds the Q_(n-1), and computes the Q_n. This way it
can compute O_n, since we assume all outputs are registered.

To contemplate combo values, we need to do this instead:


```cpp
    void applyClockEdge(ClockId clock,
                        edge_t edge,
                        std::span<const RuntimeInputUpdate> sync_inputs_before,);
                        std::span<const RuntimeInputUpdate> sync_inputs_after);
```

This way, we can immediately compute the combo values with the `_after` values.

There is a redundancy here and it is passing the `_after` values _again_ as the
`_before` values of the next clock cycle. But it is much better to do it this
way, to avoid once and for all the damn convention of values before/after clock.
We just pass the transition to the runtime.

# Algorithm for clock update

We have received clock edge N. We have as inputs/known values

* Inputs I_(n-1) and I_n
* Flops Q_(n-1)
* Outputs O_(n-1)
* Internal values X_(n-1)

We want to obtain

* Flops Q_n
* Flops O_n
* Internals X_(n-1)

We must do this

* Compute _all_ combo values with I_(n-1), Q_(n-1)
* Propagate flop inputs to outputs: we now have Q_n
* Compute _all_ combo values with I_n, Q_n

Internals, just like outputs, are just a combo function of flops and inputs.
The "compute _all_ combo" computes both outputs _and_ internals

