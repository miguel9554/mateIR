// External black box: never elaborated, only its port list is extracted.
// Deliberately shipped without an ext_nodomains.domains.yaml sidecar.
module ext_nodomains (
    input  logic       clk,
    input  logic [7:0] din,
    output logic [7:0] dout
);
    initial begin
        $display("this body is never extracted");
    end
endmodule
