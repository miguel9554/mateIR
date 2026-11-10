package pan_fail_pkg;
    typedef logic [3:0] arr_t [2];
endpackage

module packed_array_named_types_unpacked_fail (
    input  logic       clk,
    input  logic [7:0] din,
    output logic [7:0] dout
);
    import pan_fail_pkg::*;
    arr_t [1:0] bad;
    always_ff @(posedge clk) dout <= din;
endmodule
