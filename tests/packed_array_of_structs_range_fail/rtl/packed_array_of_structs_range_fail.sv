package pas_rng_pkg;
    typedef struct packed { logic done; logic [1:0] code; } rsp_t;
endpackage

module packed_array_of_structs_range_fail (
    input  logic       clk,
    input  logic [5:0] din,
    output logic [5:0] dout
);
    import pas_rng_pkg::*;
    rsp_t [1:0] m;
    always_comb begin
        m[1:0] = din;
    end
    always_ff @(posedge clk) dout <= m;
endmodule
