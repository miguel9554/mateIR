// A child output port cannot drive a parent input port: `.*` matches the same-named parent input,
// which is not a drivable net or variable in the parent.
module poti_child (
    output wire x
);
    assign x = 1'b1;
endmodule

module port_output_to_input_fail (
    input wire x,
    output wire y
);
    poti_child u (.*);
    assign y = x;
endmodule
