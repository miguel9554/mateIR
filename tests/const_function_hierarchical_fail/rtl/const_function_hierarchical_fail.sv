package const_function_hierarchical_fail_pkg;
    function automatic int f(input int n);
        return top_hierarchy.signal_name;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_hierarchical_fail;
endmodule
