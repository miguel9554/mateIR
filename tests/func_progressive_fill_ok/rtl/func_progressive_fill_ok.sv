// Legal progressive fills: every read only consumes bits that are already written, although the
// target is still incomplete (a function local, an always_comb target).
module func_progressive_fill_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [3:0] x,
    output logic [7:0] q_1,
    output logic [7:0] q_2
);
    logic [7:0] o1;
    logic [7:0] o2;

    function automatic logic [7:0] f(input logic [3:0] v);
        logic [7:0] t;
        t[3:0] = v;
        t[7:4] = t[3:0] + 4'd1;   // reads only covered bits of a half-written local
        return t;
    endfunction

    assign o1 = f(x);

    always_comb begin
        o2[3:0] = x;
        o2[7:4] = o2[3:0] ^ 4'hA;   // reads only covered bits of a half-written comb target
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q_1 <= 8'h00;
        else        q_1 <= o1;

    always_ff @(posedge clk)
        q_2 <= o2;
endmodule
