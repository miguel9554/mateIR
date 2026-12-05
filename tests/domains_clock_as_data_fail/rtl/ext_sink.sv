// External black box: never elaborated, only its port list is extracted.
module ext_sink (
    input  logic       clk,
    input  logic [7:0] wdata,
    output logic [7:0] rdata
);
    initial begin
        $display("this body is never extracted");
    end
endmodule
