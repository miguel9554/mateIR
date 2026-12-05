// External black box: never elaborated, only its port list is extracted.
module ext_async_src (
    input  logic clk,
    output logic dout
);
    initial begin
        $display("this body is never extracted");
    end
endmodule
