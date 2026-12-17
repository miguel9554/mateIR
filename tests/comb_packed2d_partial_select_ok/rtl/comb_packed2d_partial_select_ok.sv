// A select chain on a 2-D packed value reads only the bits of the final select: t[1][3:0] is
// fine while t[1][7:4] is still unwritten; the same progressive fill in a function local.
module comb_packed2d_partial_select_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [3:0] a,
    input  logic [3:0] b,
    input  logic [3:0] c,
    output logic [15:0] q_1,
    output logic [3:0]  q_2,
    output logic [15:0] q_3
);
    logic [1:0][7:0] t;
    logic [15:0] y1, y3;
    logic [3:0]  z;

    function automatic logic [15:0] f(input logic [3:0] v);
        logic [1:0][7:0] m;
        m[0][3:0] = v;
        m[0][7:4] = m[0][3:0] + 4'd1;
        m[1] = '0;
        return m;
    endfunction

    always_comb begin
        t[1][3:0] = a;
        z = t[1][3:0];
        t[1][7:4] = b;
        t[0] = {c, c};
    end
    assign y1 = t;
    assign y3 = f(a);

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q_1 <= 16'h0000;
        else        q_1 <= y1;
    always_ff @(posedge clk) begin
        q_2 <= z;
        q_3 <= y3;
    end
endmodule
