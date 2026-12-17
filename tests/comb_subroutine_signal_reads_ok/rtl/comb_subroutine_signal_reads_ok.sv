// A function reads a module signal the calling block does not write (driven by a later block); a
// task writes a block target before the block reads it.
module comb_subroutine_signal_reads_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    output logic [7:0] q_1,
    output logic [7:0] q_2,
    output logic [7:0] q_3
);
    logic [7:0] u, v, w1, w2, w3;

    function automatic logic [7:0] f(input logic [7:0] x);
        return x + u;
    endfunction

    task automatic tk(input logic [7:0] x, output logic [7:0] o);
        o = x ^ 8'h5A;
    endtask

    always_comb begin
        w1 = f(a);
    end
    always_comb begin
        tk(a, v);
        w2 = v + 8'd1;
    end
    always_comb u = a ^ 8'h0F;
    always_comb begin
        w3 = f(w1);
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q_1 <= 8'h00;
        else        q_1 <= w1;
    always_ff @(posedge clk) begin
        q_2 <= w2;
        q_3 <= w3;
    end
endmodule
