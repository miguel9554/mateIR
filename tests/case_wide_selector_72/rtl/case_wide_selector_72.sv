// A 72-bit case selector with 64-bit (int64) items and a default, and a 64-bit selector whose
// items are at or above 2^63 (an unsigned switch with ULL labels in the generated model).

module case_wide_selector_72 (
    input  wire         clk,
    input  wire         rst_n,
    input  wire  [7:0]  hi,
    input  wire  [63:0] lo,
    input  wire  [7:0]  d,
    output logic [7:0]  y_q,
    output logic [7:0]  v_q,
    output logic [7:0]  w_q
);
    logic [71:0] sel;
    logic [7:0] y, v;

    assign sel = {hi, lo};

    always_comb begin
        case (sel)
            64'd5:                   y = d;
            64'hFFFF_FFFF_FFFF_FFFF: y = ~d;
            64'h8000_0000_0000_0000: y = 8'h3c;
            default:                 y = 8'h01;
        endcase
    end

    always_comb begin
        case (lo)
            64'hFFFF_FFFF_FFFF_FFFF: v = d;
            64'h8000_0000_0000_0001: v = ~d;
            64'd7:                   v = 8'h77;
            default:                 v = 8'h02;
        endcase
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            y_q <= 8'h00;
            v_q <= 8'h00;
        end else begin
            y_q <= y;
            v_q <= v;
        end
    end

    always_ff @(posedge clk) w_q <= y + v;
endmodule
