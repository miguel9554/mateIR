package pas_oob_pkg;
    typedef struct packed { logic done; logic [1:0] code; } rsp_t;
endpackage

module packed_array_of_structs_oob_fail (
    input  logic       clk,
    input  logic [5:0] din,
    output logic [2:0] dout
);
    import pas_oob_pkg::*;
    rsp_t [1:0] m;
    assign m = din;
    always_ff @(posedge clk) dout <= m[2];
endmodule
