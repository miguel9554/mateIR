module pragma_translate_off_mismatch_fail (
    input  logic clk,
    output logic [3:0] count
);

    // pragma translate_off
    initial begin
        $display("missing translate_on");
    end

    always_ff @(posedge clk) begin
        count <= count + 4'd1;
    end

endmodule
