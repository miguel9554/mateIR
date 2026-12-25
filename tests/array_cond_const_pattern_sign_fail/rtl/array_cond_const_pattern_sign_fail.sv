module array_cond_const_pattern_sign_fail;
    typedef logic signed [7:0] signed_t [0:1];
    typedef logic [7:0] unsigned_t [0:1];
    localparam signed_t K = 1'b0 ? unsigned_t'{8'h91, 8'ha7} : (1'b0 ? unsigned_t'{8'h0, 8'h0} : unsigned_t'{8'h81, 8'h26});
endmodule
