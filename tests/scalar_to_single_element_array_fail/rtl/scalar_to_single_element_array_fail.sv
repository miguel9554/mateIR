module scalar_to_single_element_array_fail (
    input logic d
);
    logic a [1];
    assign a = d;
endmodule
