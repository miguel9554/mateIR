We want to add support to casez statement.

In casez, we can have overlap between statements. For a "normal" casez (no
unique modifier), the overlap is defined by _priority_: the case defined first
is the one with priority for the overlap.

Things change with the "unique casez". For this construct, the overlap values
are _specified_ to be illegal, not happening. So they _must_ have the don't care
value assigned to them.
