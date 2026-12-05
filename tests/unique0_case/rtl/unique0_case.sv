// unique0 case: no match is not a violation. It takes the default item if there is one, else the
// flop keeps its value. The RTL never drives an overlap (the one-hot selector is sanitized).

module unique0_case (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [1:0] sel,
    input  wire [3:0] raw,
    input  wire [7:0] d,
    output logic [7:0] a_q,
    output logic [7:0] b_q,
    output logic [7:0] c_q,
    output logic [7:0] e_q
);
    // At most one bit set (the lowest one of raw); zero when raw is zero.
    logic [3:0] oh;
    assign oh = raw & (~raw + 4'd1);

    // sel == 3 matches no item: a_q keeps its value.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) a_q <= 8'h00;
        else begin
            unique0 case (sel)
                2'd0: a_q <= d;
                2'd1: a_q <= ~d;
                2'd2: a_q <= d ^ 8'h55;
            endcase
        end
    end

    // Same, with a default item for the no-match value, and no async reset.
    always_ff @(posedge clk) begin
        unique0 case (sel)
            2'd0: b_q <= d;
            2'd3: b_q <= ~d;
            default: b_q <= 8'ha5;
        endcase
    end

    // case (1'b1): no bit set keeps the value.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) c_q <= 8'h00;
        else begin
            unique0 case (1'b1)
                oh[0]: c_q <= d;
                oh[1]: c_q <= ~d;
                oh[2]: c_q <= d + 8'd1;
                oh[3]: c_q <= d ^ 8'hff;
            endcase
        end
    end

    // case (1'b1) with a default item for no bit set.
    always_ff @(posedge clk) begin
        unique0 case (1'b1)
            oh[0]: e_q <= d;
            oh[2]: e_q <= ~d;
            default: e_q <= 8'h3c;
        endcase
    end
endmodule
