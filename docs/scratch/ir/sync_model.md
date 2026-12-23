# Overview

In our model of synchronizity, there are two groups of signals:

* Synchornic signals
* Asynchronic signals

Sync signals update with respect to another signal which we call "clock". The
clock can be an async or sync signal. If it is a sync signal, it means it's
derived from another clock.

So, we can denote the signal domain as:

* Signal synchronic to clock C: S(C)
* Asynchronic signal: A

We need to know how to determine the domain of a signal. We'll analyze how to
proceed for sequential elements and then for combinational elements.

# Sequential elements

We'll start by analyzing what is the domain of a flop _output_. We have two
cases: with and without async reset.

## Flop _without_ async reset

For a flop, it is _trivial_. A flop (or any memory element), is clocked by a
clock C. So, the output of a flop is synchrnous to C. We can say, for a flop F
with clock C, domain(Q) = S(C).

## Flop _with_ async reset

It becomes a bit trickier when the flop has an _async_ reset. Because, in that
case, _synchronizity_ is actually dependant on the reset value. It is however,
dependant on a _very_ particular way.

* For unasserted value of reset R, the flop is _identical_ to reset-less flop,
  meaning, domain(Q) = S(C)
* Upon assertion of reset R, the flop _immediately_ goes to reset value,
  staying constant at this value for the duration of reset assertion.
* Upon deassertion of reset R, the flop stays at reset value _until_ the next
  (active) clock edge, upon the which _usual_ transfer function takes place.

So, we know the _precise_ way in which the reset affects the clock. It is no
longer a signal with "pure" domain S(C). Regarding update of output Q, we know
it is updated in _just_ two cases:

* Active edge of clock C
* Active edge of reset R (R going from inactive to active state)

It is important to note that the _inactive_ edge of both R and C are irrelevant.

So, for a flop with clock C and async reset R, we denote the domain of its
output Q as domain(Q) = S(C,R).

## Summary

Given the two flop types available (_without_ and _with_ async reset), we have
two possible domains at the Q outoput of flops:

* domain(Q) = S(C) for flop without async reset
* domain(Q) = S(C,R) for flop with async reset

## Flop input

Now the question is, what are the admittable domains at the input of a flop.

## Flop _without_ async reset

A flop without async reset will sample the input signal at _every_ clock cycle.
Then, it is _not_ admissible to connect

* Signal with domain S(C2) where C2 != C
* Signal with domain S(C,R), regardless of C being same clock. the reset adds a
  second source of transitions which is completly async of clock C

The only way in which 2) is valid is if the reset R is _guranteed_ to be
asserted synchronously to clock C. In that case, timing analysis can be made.
Again, _deassert_ of reset is irrelevant (for the capturing flop)

-> this is not the same as the _reset synchronizer_. This system _just_
guarantees that reset is synchronously deasserted, so that recovery and removal
are _not_ violated.

So, a reset synchronizer seems to have no effect in this regard, since it only
guarantees synchronous deassertion, but not synchronous assertion. So, it is not
a valid solution to connect a signal with domain S(C,R) to a flop without async
reset.

Under this model, connecting at the input of a flop with _no_ async reset and
clock C a signal with domain S(C,R) is not valid, because the reset adds a
second source of transitions which is completly async of clock C, so we _can_
have timing violations. We could do this connection if we _assume_ that
functionally, the reset state of the signal with domain S(C,R) takes the system
to a known state for _enough_ time for any metastability to be cleaned.

So, being strict, a signal with domain S(C) can _only_ have as input a signal
with domain S(C). It may have a signal with async domain A if the flop is a
synchronizer.

# Async signals

We have async signals. Async signals are synchronous to an unknown clock
(via sampling theorem we can say any signal can be represented in this way).
Here, "unknown clock" means a clock whose waveform is not available on any
signal.

What this implies, is that it is impossible via STA to guarantee timing margins
by connecting this signal to a flop. Because, by definition, the clock driving
this signal is unavailable, and thus, the flop will be clocked by a different
clock than the one driving the signal.

That way, if we have two signals S1 and S2, each with domain S1.D and S2.D

# What can we do?

CDC is relatively easy, it's _local_, a launch-capture flop path. Either same
clocks, if diffferent, we just need to know that the capturing flop _is_ a
synchronizer.

RDC is _much_ harder. We don't have a "synchronizer" structure to guarantee
clean crossing. We must (I think) rely on functional behavior, such as
downstream logic being sync-reset or something else.

We have two options for the IR:
* Make it "dumber": it just describes connections. _Then_ a static tool can
  analyze the IR and determine wheter reset/clock violations are present or not.
* Fulfill the promise of "only valid circuits in the IR".

I think 1) is easy but a bit lame. 2) is possible but at least w.r.t. reset is
_hard_, and not clear how to (or even if possible).

Proably best option we have now is a middle ground. Implement 2) for CDC, and
leave RDC as a version 1). We will guarantee though we know which reset each
flop has, meaning, the unique resets of de design. The IR _will_ be a big gain
w.r.t. a Verilog netlist.

We need to provide the unique list of resets and flops affected. Then we can do
some heuristic RDC.
