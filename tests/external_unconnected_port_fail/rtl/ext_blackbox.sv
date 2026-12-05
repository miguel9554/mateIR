// External black box: never elaborated, only its port list is extracted.
module ext_blackbox (
    input  logic       clk,
    input  logic [7:0] din,
    output logic [7:0] dout
);
    initial begin
        $display("this body is never extracted");
    end
endmodule
