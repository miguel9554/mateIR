// Submodule output ports drive single bits of a packed signal declared inside a
// named for-generate block: .o(v[1]) and .o(v[0]), once per iteration, then the
// whole local vector is read.
module gen_outport_leaf (
    input  wire a,
    output wire o
);
    assign o = ~a;
endmodule

module gen_outport_local_target (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a_i,
    input  wire [7:0]  b_i,
    output reg  [7:0]  y_arst_o,
    output reg  [7:0]  y_o
);
    wire [7:0] w;

    for (genvar i = 0; i < 4; i = i + 1) begin : g
        logic [1:0] v;
        gen_outport_leaf u_hi (.a(a_i[i]), .o(v[1]));
        gen_outport_leaf u_lo (.a(b_i[i]), .o(v[0]));
        assign w[i*2 +: 2] = v;
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_arst_o <= 8'h00;
        else        y_arst_o <= w;
    end

    always @(posedge clk) begin
        y_o <= {w[3:0], w[7:4]};
    end
endmodule
