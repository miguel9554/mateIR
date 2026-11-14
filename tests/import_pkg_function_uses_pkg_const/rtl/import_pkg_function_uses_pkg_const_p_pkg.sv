package import_pkg_function_uses_pkg_const_p;
    localparam logic [7:0] K = 8'd10;
    function automatic logic [7:0] addk(input logic [7:0] d);
        addk = d + K;
    endfunction
endpackage
