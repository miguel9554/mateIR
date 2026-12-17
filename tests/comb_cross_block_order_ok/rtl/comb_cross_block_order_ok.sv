// A block that only READS a signal is unaffected by where the signal's driver sits in the source:
// reader blocks come first, the drivers (an always_comb writing two slices, a continuous assign
// writing two slices, an always_ff writing two slices of q, a submodule output) come later.
module comb_cross_block_order_sub (
    input  logic [7:0] i,
    output logic [7:0] o
);
    assign o = ~i;
endmodule

module comb_cross_block_order_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    output logic [7:0] q_1,
    output logic [7:0] q_2
);
    logic [7:0] w1, w2, w3, w4;
    logic [7:0] r1, r2;

    // Readers: whole reads, then slice reads, of signals driven further down.
    always_comb begin
        r1 = w1 ^ w2 ^ w3 ^ w4;
    end
    always_comb begin
        r2[3:0] = w1[3:0] + w2[7:4];
        r2[7:4] = w3[7:4] ^ w4[3:0];
    end

    // Drivers, later in the source.
    always_comb begin
        w1[3:0] = a[3:0];
        w1[7:4] = a[7:4] ^ 4'h3;
    end
    assign w2[3:0] = a[7:4];
    assign w2[7:4] = a[3:0] + 4'd1;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) w3 <= 8'h00;
        else begin
            w3[3:0] <= a[3:0];
            w3[7:4] <= a[7:4];
        end
    comb_cross_block_order_sub u_sub (.i(a), .o(w4));

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q_1 <= 8'h00;
        else        q_1 <= r1;
    always_ff @(posedge clk)
        q_2 <= r2;
endmodule
