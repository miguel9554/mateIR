package import_wildcard_function_shadowed_p;
    function automatic logic [7:0] f(input logic [7:0] x);
        f = x + 8'd3;
    endfunction
endpackage
