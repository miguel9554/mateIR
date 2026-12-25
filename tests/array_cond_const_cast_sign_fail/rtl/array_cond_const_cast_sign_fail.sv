module array_cond_const_cast_sign_fail;
    typedef logic signed [7:0] signed_t [0:1];
    typedef logic [7:0] unsigned_t [0:1];
    localparam unsigned_t K = 1'b1 ? (signed_t'(16'h91a7)) : signed_t'(16'h0);
endmodule
