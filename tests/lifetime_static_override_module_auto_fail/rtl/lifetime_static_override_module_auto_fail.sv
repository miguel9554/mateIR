// An own `static` keyword overrides `module automatic` (IEEE 1800-2023 13.4.2): the keyword-less local is static.
module automatic lifetime_static_override_module_auto_fail (input logic [7:0] a, output logic [7:0] y);
    function static logic [7:0] f(input logic [7:0] v);
        int x = 5;
        x = x + 32'(v);
        return x[7:0];
    endfunction
    assign y = f(a);
endmodule
