We can think of two case "types"

* Case
* Casez

For the moment, no support for casez.

For case, we have two "flavors":

1. Case with variable expression and constant items
2. Case with constant expression and variable items

What's important, is that for 1), the unique keyword makes _no_ difference. By
definition, the cases _unique_ in a var. expr with constant items. The only
"real" info added would be that the case _must_ be complete.

For 2), it's different, because we have many unrelated expressions, so the
unique keyword would be enforcing the fact that they are disjoint, and would
enable different optimizations.
What's important is, to understand how can we model this at the _functional_
level, which is the level we work at. Is it sufficient to insert a X (don't
care) operator and use it?

## Another view

Unique has only 2 effects:

* Make the overlap cases be X
* Make the unspecified cases be X
