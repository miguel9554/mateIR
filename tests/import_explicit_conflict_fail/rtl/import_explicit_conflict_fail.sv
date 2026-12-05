package pkg;
    localparam logic [7:0] S = 8'd1;
endpackage

module import_explicit_conflict_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    import pkg::S;
    localparam logic [7:0] S = 8'd2;
    assign y = a + S;
endmodule
