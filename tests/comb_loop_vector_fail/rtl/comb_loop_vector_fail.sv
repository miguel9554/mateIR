module comb_loop_vector_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [15:0] q, q_plain
);
    logic [15:0] o;
    function automatic logic [7:0] f(input logic [7:0] a);
        return a + 8'd1;
    endfunction
    assign o[7:0] = d;
    assign o[15:8] = f(o[7:0]);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= o;
    always_ff @(posedge clk) q_plain <= o;
endmodule
