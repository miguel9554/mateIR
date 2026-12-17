module elab_error_fail (
    input wire clk,
    input wire rst_n
);
    $error("unsupported configuration %s", "test");
endmodule
