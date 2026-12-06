// Red/green check for the DPI wrapper's comb-output timing (not a regression test).
// Uses legacy-style #0 drives on purpose (exception to testcase-rules driving rules).
// Each posedge: din changes in the Inactive region (after every Active process,
// before NBA), then the TB snapshots gpio, also before NBA.
//   RTL: obs_in = q_old ^ din_new; gpio settles to q_new ^ din_new.
//   Current wrapper: commits q in Active and NBA-writes gpio from the pre-#0 din, so
//   obs_o sees q_new (post-edge state before NBA) and gpio stays stale (NBA overwrite).
module uut_tb(
    uut_if.master _if
);
    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1ns _if.rst_n = 1'b0;
        #12ns _if.rst_n = 1'b1;
    end

    initial begin
        _if.din    = 8'h00;
        _if.obs_in = 8'h00;
    end

    always @(posedge _if.clk) begin
        #0 _if.din = _if.din + 8'd3;
        #0 _if.obs_in = _if.gpio;
    end

    // Bounded run: ~200 clock cycles.
    initial begin
        #2us;
        $finish;
    end
endmodule
