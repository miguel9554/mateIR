// One always_comb per element of an unpacked array chain, each reading the element an EARLIER
// generate iteration wrote (LRM 9.2.2.2: distinct longest static prefixes).
// An array is one variable to the simulator: these lint warnings are about that, not the design.
/* verilator lint_off MULTIDRIVEN */
/* verilator lint_off ALWCOMBORDER */
/* verilator lint_off UNOPTFLAT */
module comb_genfor_chains_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [3:0] x,
    input  logic       cin,
    output logic       q_1,
    output logic       q_2
);
    localparam int N = 4;
    logic c [N+1];
    logic d [N+1];

    assign c[0] = cin;
    for (genvar i = 0; i < N; i++) begin : g_up
        always_comb begin
            c[i+1] = c[i] & x[i];
        end
    end

    // A second chain, OR instead of AND.
    assign d[0] = ~cin;
    for (genvar i = 0; i < N; i++) begin : g_up2
        always_comb begin
            d[i+1] = d[i] | x[i];
        end
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q_1 <= 1'b0;
        else        q_1 <= c[N];
    always_ff @(posedge clk)
        q_2 <= d[N];
endmodule
