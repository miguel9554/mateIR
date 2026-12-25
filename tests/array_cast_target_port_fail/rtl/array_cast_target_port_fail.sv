module array_cast_target_port_fail(input logic [17:0] x);
    typedef logic [8:0] source_t [0:1];
    child u(.p(source_t'(x)));
endmodule

module child(input logic [7:0] p [0:1]);
endmodule
