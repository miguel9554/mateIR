// In a static function a keyword-less local is static: its initializer would run once (storage).
module lifetime_static_keywordless_init_fail (input logic [7:0] a, output logic [7:0] y);
    function logic [7:0] f(input logic [7:0] v);
        int x = 0;
        x = x + 32'(v);
        return x[7:0];
    endfunction
    assign y = f(a);
endmodule
