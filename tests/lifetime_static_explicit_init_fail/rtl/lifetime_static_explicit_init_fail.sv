// `static int x = 0;` in a static function: the initializer runs once (storage).
module lifetime_static_explicit_init_fail (input logic [7:0] a, output logic [7:0] y);
    function static logic [7:0] f(input logic [7:0] v);
        static int x = 0;
        x = x + 32'(v);
        return x[7:0];
    endfunction
    assign y = f(a);
endmodule
