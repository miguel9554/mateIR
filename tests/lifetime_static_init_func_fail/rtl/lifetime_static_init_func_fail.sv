// A static variable's initializer runs once: it would be storage, even in an automatic function.
module lifetime_static_init_func_fail (input logic [7:0] a, output logic [7:0] y);
    function automatic logic [7:0] f(input logic [7:0] v);
        static int x = 0;
        x = x + 32'(v);
        return x[7:0];
    endfunction
    assign y = f(a);
endmodule
