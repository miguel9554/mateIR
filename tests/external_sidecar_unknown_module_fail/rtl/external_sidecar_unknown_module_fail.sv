// A `<module>.external.yaml` naming a module that no source file declares is a
// typo, not a black box: it must fail loudly rather than silently do nothing.
module external_sidecar_unknown_module_fail (
    input  logic clk,
    input  logic rstn,
    input  logic din,
    output logic dout
);

    always_ff @(posedge clk or negedge rstn) begin
        if (!rstn) dout <= 1'b0;
        else       dout <= din;
    end

endmodule
