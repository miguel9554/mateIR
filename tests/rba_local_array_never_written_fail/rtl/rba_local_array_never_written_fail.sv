// Element arr[1] of an unpacked array local is never written.
module rba_local_array_never_written_fail (input logic [3:0] a, output logic [3:0] z);
    function automatic logic [3:0] g(input logic [3:0] v);
        logic [3:0] arr [2];
        arr[0] = v;
        return arr[1];
    endfunction
    assign z = g(a);
endmodule
