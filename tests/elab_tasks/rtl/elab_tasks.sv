module elab_tasks_child #(parameter int ID = 0) ();
    localparam Label = "ready";
    $info("%m id=%0d %s", ID, Label);
    for (genvar i = 0; i < 2; i++) begin : g
        if (i == ID) begin : selected
            $warning("%m value=%d hex=%h short=%0h x=%x bits=%b %%",
                     4'd3, 8'h0a, 8'h0a, 8'h0a, 4'b0010);
        end
        if (i > 1) begin : skipped
            $fatal(1, "%t", $time);
        end
    end
endmodule

module elab_tasks_unused ();
    $error("%t", $time);
endmodule

module elab_tasks (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] reset_out, noreset_out
);
    elab_tasks_child #(.ID(0)) u0 ();
    elab_tasks_child #(.ID(1)) u1 ();

    case (1)
        1: begin : chosen
            $info("%m selected");
        end
        default: begin : skipped
            $fatal(0, "%t", $time);
        end
    endcase

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) reset_out <= '0;
        else reset_out <= d;

    always_ff @(posedge clk) noreset_out <= d;
endmodule
