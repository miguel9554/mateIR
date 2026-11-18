// A signed 4-bit selector against int items: -1 matches 4'b1111 (the leaf extended by its sign
// equals the item); 8 and -9 are not 4-bit signed values and never match.

module case_signed_selector (
    input  wire               clk,
    input  wire               rst_n,
    input  wire signed [3:0]  s4,
    input  wire        [7:0]  d,
    output logic       [7:0]  y_q,
    output logic       [7:0]  w_q
);
    logic [7:0] y;

    always_comb begin
        case (s4)
            -1:      y = d;
            7:       y = ~d;
            -8:      y = 8'h80;
            8:       y = 8'hee;
            -9:      y = 8'hdd;
            default: y = 8'h00;
        endcase
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_q <= 8'h00;
        else y_q <= y;
    end

    always_ff @(posedge clk) w_q <= y + 8'd1;
endmodule
