package pas_cat_pkg;
    typedef struct packed { logic done; logic [1:0] code; } rsp_t;
endpackage

module packed_array_of_structs_unpacked_concat_fail (
    input  logic       clk,
    input  logic [5:0] din,
    output logic [5:0] dout
);
    import pas_cat_pkg::*;
    localparam rsp_t UA [2] = '{3'b101, 3'b010};
    localparam logic [5:0] C2 = {UA};
    always_ff @(posedge clk) dout <= din ^ C2;
endmodule
