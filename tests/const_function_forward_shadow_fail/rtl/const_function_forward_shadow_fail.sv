package forward_shadow_q;
    localparam int K = 1;
endpackage

package forward_shadow_p;
    import forward_shadow_q::*;
    localparam int X = f();
    localparam int K = 2;
    function automatic int f();
        return K;
    endfunction
endpackage

module const_function_forward_shadow_fail;
endmodule
