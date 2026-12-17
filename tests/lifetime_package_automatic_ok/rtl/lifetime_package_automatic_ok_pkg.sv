package automatic lifetime_pkg_auto_pkg_s3;
    function logic [7:0] g(input logic [7:0] v);
        int x = 9;
        x = x + 32'(v);
        return x[7:0];
    endfunction
endpackage
