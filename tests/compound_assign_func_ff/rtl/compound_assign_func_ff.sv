module compound_assign_func_ff (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    output logic [7:0] o
);
    function automatic logic [7:0] acc3(input logic [7:0] x);
        logic [7:0] t;
        t = x;
        t += 8'd3;
        t ^= x;
        t <<= 1;
        return t;
    endfunction

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) o <= 8'd0;
        else        o <= acc3(a);
    end
endmodule
