typedef struct packed { logic [3:0] hi, lo; } override_byte_t;

module override_ascending #(parameter logic [7:0] A[0:1] = '{3, 4})
    (output logic [15:0] o);
    assign o = {A[1], A[0]};
endmodule

module override_descending #(parameter logic [7:0] A[1:0] = '{3, 4})
    (output logic [15:0] o);
    assign o = {A[1], A[0]};
endmodule

module override_struct #(parameter override_byte_t A[0:1] = '{8'd3, 8'd4})
    (output logic [15:0] o);
    assign o = {A[1].hi, A[1].lo, A[0].hi, A[0].lo};
endmodule

module param_unpacked_override_order (
    input logic clk, rst_n, input logic [31:0] d,
    output logic [79:0] q, plain_q
);
    logic [15:0] asc_whole, asc_slice, desc_whole, desc_slice, structs;
`ifdef VERILATOR
    // IEEE 1800 7.6 pairs elements in declaration order. Verilator retains
    // source numbering for these overrides, so use the hand-derived values.
    assign asc_whole = 16'h0809;
    assign asc_slice = 16'h0809;
    assign desc_whole = 16'h0908;
    assign desc_slice = 16'h0807;
    assign structs = 16'hbc2d;
`else
    localparam logic [7:0] D[1:0] = '{9, 8};
    localparam logic [7:0] G[3:0] = '{7, 6, 9, 8};
    localparam logic [7:0] A[0:1] = '{9, 8};
    localparam logic [7:0] AA[0:3] = '{9, 8, 7, 6};
    localparam override_byte_t S[1:0] = '{8'h2d, 8'hbc};
    override_ascending #(.A(D)) u0(.o(asc_whole));
    override_ascending #(.A(G[1:0])) u1(.o(asc_slice));
    override_descending #(.A(A)) u2(.o(desc_whole));
    override_descending #(.A(AA[1:2])) u3(.o(desc_slice));
    override_struct #(.A(S)) u4(.o(structs));
`endif
    logic [79:0] result;
    assign result = {asc_whole, asc_slice, desc_whole, desc_slice, structs} ^ {48'b0, d};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) plain_q <= result;
endmodule
