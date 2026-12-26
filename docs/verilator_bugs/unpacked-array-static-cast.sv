module repro(output logic [31:0] bits);
    typedef logic [7:0] row_t [2];
    assign bits = $bits(row_t'(16'h12ab));
endmodule
