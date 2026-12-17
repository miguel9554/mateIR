// Unpacked array initializers are not supported.
module lifetime_array_init_fail (input logic [7:0] a, output logic [7:0] y);
    function automatic logic [7:0] f(input logic [7:0] v);
        logic [7:0] arr [2] = '{8'd1, 8'd2};
        return arr[0] + v;
    endfunction
    assign y = f(a);
endmodule
