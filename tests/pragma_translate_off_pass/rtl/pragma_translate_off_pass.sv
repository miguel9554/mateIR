module pragma_translate_off_pass (
    input  logic clk,
    input  logic rst_n,
    output logic [3:0] count
);

    logic [3:0] next_count;

    // pragma translate_off
    // Simulation-only initial block: mate would reject this if not stripped.
    initial begin
        $display("initial block");
    end

    // Simulation-only final block.
    final begin
        $display("final block");
    end

    // Concurrent assertion referencing simulation-only constructs.
    assert property (@(posedge clk) count !== 4'bx);
    // pragma translate_on

    //pragma translate_off
    initial begin
        $display("compact pragma");
    end
    //pragma   translate_on

    always_comb begin
        next_count = count + 4'd1;
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n)
            count <= 4'd0;
        else
            count <= next_count;
    end

endmodule
