// Absorbing identities: every *_k output is constant regardless of the async
// input `as`, so it can be declared sync to clk. q_* are ordinary flops
// (with and without async reset) mixed with the folded logic.
module fold_absorbing_identities (
    input  logic        clk,
    input  logic        rst_n,
    input  logic        as,
    input  logic [7:0]  a8,
    input  logic [39:0] a40,
    output logic        and1_k,
    output logic [7:0]  and8_k,
    output logic [39:0] and40_k,
    output logic [7:0]  or8_k,
    output logic [39:0] or40_k,
    output logic [39:0] mul40_k,
    output logic        land_k,
    output logic        lor_k,
    output logic [7:0]  mix_q,
    output logic [39:0] q40,
    output logic        q_r
);
    logic [39:0] z40;
    assign z40 = 40'd0;
    assign and1_k  = as & 1'b0;
    assign and8_k  = {8{as}} & 8'h00;
    assign and40_k = a40 & z40;
    assign or8_k   = {8{as}} | 8'hFF;
    assign or40_k  = (a40 ^ {40{as}}) | {40{1'b1}};
    assign mul40_k = (a40 ^ {40{as}}) * 40'd0;
    assign land_k  = as && 1'b0;
    assign lor_k   = as || 1'b1;

    // Folded values feed registered logic too.
    always_ff @(posedge clk) begin
        mix_q <= (a8 & and8_k) | (or8_k & a8) | {7'd0, land_k};
        q40   <= a40 + mul40_k + (or40_k & 40'hFF);
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q_r <= 1'b0;
        else        q_r <= a8[0] ^ lor_k;
    end
endmodule
