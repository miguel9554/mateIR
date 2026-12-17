module elab_format_fail (
    input wire clk,
    input wire rst_n
);
    $info("unsupported %f", 42);
endmodule
