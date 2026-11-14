// A module-level function reads the module wire x; the calling generate block
// declares an unpacked array x of the same name.
module func_lexical_scope_wire_array (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a_i,
    input  wire [7:0] b_i,
    input  wire [7:0] c,
    output wire [7:0] o,
    output wire [7:0] q
);
    wire [7:0] x;
    assign x = a_i ^ b_i;
    function automatic logic [7:0] fw(input logic [7:0] d);
        fw = x + d;
    endfunction

    if (1) begin : g
        wire [7:0] x [0:1];
        assign x[0] = a_i;
        assign x[1] = b_i;
        assign o = fw(c);
        assign q = x[0] + x[1];
    end
endmodule
