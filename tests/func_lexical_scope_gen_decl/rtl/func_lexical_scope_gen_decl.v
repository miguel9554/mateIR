// A function declared inside a generate block sees that block's locals.
module func_lexical_scope_gen_decl (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a_i,
    input  wire [7:0] c,
    output wire [7:0] o
);
    wire [7:0] w;
    assign w = a_i;

    if (1) begin : g
        wire [7:0] w;
        assign w = a_i + 8'd1;
        function automatic logic [7:0] gf(input logic [7:0] d);
            gf = w + d;
        endfunction
        assign o = gf(c);
    end
endmodule
