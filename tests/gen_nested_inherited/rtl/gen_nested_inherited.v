// A named block declares x; a for-generate nested in it drives x[i] through a
// submodule output port and x[i+2] by assign. The iterations also read a
// module-level wire (a_mod) and a name from the outer block (x).
module gen_nested_leaf (
    input  wire a,
    output wire o
);
    assign o = ~a;
endmodule

module gen_nested_inherited (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a_i,
    input  wire [7:0]  b_i,
    output reg  [7:0]  y_arst_o,
    output reg  [7:0]  y_o
);
    wire [7:0] a_mod;
    wire [7:0] res_w;
    assign a_mod = a_i ^ b_i;

    if (1) begin : outer
        logic [3:0] x;
        logic [3:0] z;
        for (genvar i = 0; i < 2; i = i + 1) begin : g_it
            gen_nested_leaf u (.a(a_mod[i]), .o(x[i]));
            assign x[i+2] = a_mod[i+2] ^ a_mod[i];
            assign z[i*2 +: 2] = x[i*2 +: 2] ^ a_mod[i*2 +: 2];
        end
        assign res_w = {z, x};
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_arst_o <= 8'h00;
        else        y_arst_o <= res_w;
    end

    always @(posedge clk) begin
        y_o <= res_w ^ a_mod;
    end
endmodule
