module array_macro_location_fail(input logic [7:0] a);
    `define INVALID(p) (p +)
    logic [7:0] y;
    assign y = `INVALID(a);
endmodule
