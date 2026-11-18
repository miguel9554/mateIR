// A 16-bit case with three sparse items lowers to one sparse MUX (three keys and a default),
// not a 65536-entry table. The second case has a context-width selector (sel + 1) and no
// default: the flop keeps its value when no item matches.

module case_sparse_16bit (
    input  wire         clk,
    input  wire         rst_n,
    input  wire  [15:0] sel,
    input  wire  [7:0]  d,
    output logic [7:0]  y_q,
    output logic [7:0]  z_q,
    output logic [7:0]  w_q
);
    logic [7:0] y;

    always_comb begin
        case (sel)
            16'd0:     y = d;
            16'd1000:  y = ~d;
            16'd40000: y = d ^ 8'h5a;
            default:   y = 8'h11;
        endcase
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_q <= 8'h00;
        else y_q <= y;
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) z_q <= 8'h00;
        else case (sel + 16'd1)
            16'd1:     z_q <= d;
            16'd1001:  z_q <= d + 8'd1;
            16'd40001: z_q <= 8'hc3;
        endcase
    end

    always_ff @(posedge clk) w_q <= y ^ z_q;
endmodule
