Run the following command:

```
make -C tests/axi_spi_slave/work/verilator | tee verilator.host.log
```

You shuold see the following around line 621:


```
[816.000000ns][AXI_CLK] Toggled axi_aclk to 1
[816.000000ns][ASYNC_RECORDER] Triggered with data 1, old_data 0, data !== old_data 1../custom-sim/stimuli/axi_aclk.txt
[816.000000ns][ASYNC_RECORDER] Recorded 1 to ../custom-sim/stimuli/axi_aclk.txt
[820.000000ns][ASYNC_RECORDER] Triggered with data 1, old_data 0, data !== old_data 1../custom-sim/stimuli/spi_sclk.txt
[820.000000ns][ASYNC_RECORDER] Recorded 1 to ../custom-sim/stimuli/spi_sclk.txt
[821.000000ns][AXI_CLK] Toggled axi_aclk to 0
[826.000000ns][AXI_CLK] Toggled axi_aclk to 1
[826.000000ns][ASYNC_RECORDER] Triggered with data 1, old_data 1, data !== old_data 0../custom-sim/stimuli/axi_aclk.txt
[831.000000ns][AXI_CLK] Toggled axi_aclk to 0
[831.000000ns][ASYNC_RECORDER] Triggered with data 0, old_data 1, data !== old_data 1../custom-sim/stimuli/axi_aclk.txt
[831.000000ns][ASYNC_RECORDER] Recorded 0 to ../custom-sim/stimuli/axi_aclk.txt
```

As you can see, each time something is toggled, the message of "triggered..." is
printed, since that message is inside the `always@(data)` block of
`async_recorder`.

For the toggle of `axi_aclk` at time 821 ns, we see *no* message. Meaning the
always block was not activated!

This bug is observed on this version, installed on arch linux:

```
Verilator 5.046 2026-02-28 rev v5.046
```

And is *not* observed on the following version, installed on ubuntu docker
image:

```
Verilator 5.020 2024-01-01 rev (Debian 5.020-1)
```
