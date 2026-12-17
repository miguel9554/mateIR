// A static function's keyword-less local has no storage: reading it before any write is an error.
module lifetime_static_read_first_fail (input logic [7:0] a, output logic [7:0] y);
    function logic [7:0] f(input logic [7:0] v);
        logic [7:0] t;
        f = t + v;
    endfunction
    assign y = f(a);
endmodule
