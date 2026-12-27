// Flops of generate blocks whose only nonblocking assignments are nested in case and for
// statements, or target a concatenation, an array element or a struct member.
module gen_nba_targets (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [1:0]  sel_i,
    input  wire [7:0]  a_i,
    input  wire [7:0]  b_i,
    output reg  [39:0] y_if_o,
    output reg  [63:0] y_for_o,
    output reg  [7:0]  y_parent_o
);
    wire [39:0] if_bits;
    wire [63:0] for_bits;

    if (1) begin : g_if
        reg [7:0] case_r;
        reg [7:0] for_r;
        reg [3:0] hi_r, lo_r;
        reg [1:0] mid_r, low_r;
        reg [1:0][3:0] arr_r;

        always @(posedge clk) begin
            case (sel_i)
                2'd0: case_r <= a_i;
                2'd1: case_r <= b_i;
                default: case_r <= a_i ^ b_i;
            endcase
            for (int i = 0; i < 8; i++) for_r[i] <= a_i[i] ^ b_i[7 - i];
            {hi_r, lo_r} <= a_i + b_i;
            case (sel_i[0])
                1'b0: arr_r[0] <= a_i[3:0];
                default: arr_r[1] <= b_i[7:4];
            endcase
        end

        always @(posedge clk or negedge rst_n) begin
            if (!rst_n) begin
                mid_r <= 2'b01;
                low_r <= 2'b10;
            end else begin
                case (sel_i[1])
                    1'b1: {mid_r, {low_r}} <= a_i[3:0] - b_i[3:0];
                    default: ;
                endcase
            end
        end

        // A module-level flop written only inside a case of a generate block.
        always @(posedge clk) begin
            case (sel_i)
                2'd0: y_parent_o <= a_i - b_i;
                2'd3: y_parent_o <= case_r;
                default: y_parent_o <= for_r;
            endcase
        end

        assign if_bits = {case_r, for_r, hi_r, lo_r, mid_r, low_r, arr_r, 4'h0};
    end

    for (genvar g = 0; g < 2; g++) begin : g_lane
        reg [7:0] nest_r;
        reg [3:0] left_r, right_r;
        struct packed { logic [3:0] hi; logic [3:0] lo; } pair_r;
        reg [7:0] arst_r;

        always @(posedge clk) begin
            for (int i = 0; i < 2; i++) begin
                if (sel_i[g]) begin
                    case (sel_i[1 - g])
                        1'b0: nest_r[i * 4 +: 4] <= a_i[i * 4 +: 4];
                        default: nest_r[i * 4 +: 4] <= b_i[i * 4 +: 4];
                    endcase
                end else begin
                    case (b_i[i])
                        1'b0: nest_r[i * 4 +: 4] <= a_i[3:0] + 4'(g);
                        default: nest_r[i * 4 +: 4] <= b_i[3:0] - 4'(i);
                    endcase
                end
            end
            case (sel_i[g])
                1'b0: {left_r, right_r} <= {b_i[3:0], a_i[3:0]};
                default: {left_r, right_r} <= a_i - b_i;
            endcase
            case (a_i[g])
                1'b0: pair_r.hi <= b_i[7:4];
                default: pair_r.lo <= a_i[7:4];
            endcase
        end

        always @(posedge clk or negedge rst_n) begin
            if (!rst_n) arst_r <= 8'h5a;
            else begin
                for (int i = 0; i < 8; i++) begin
                    if (a_i[i]) begin
                        case (sel_i)
                            2'd0: arst_r[i] <= b_i[i];
                            2'd1: arst_r[i] <= ~b_i[i];
                            default: arst_r[i] <= 1'(g);
                        endcase
                    end
                end
            end
        end

        assign for_bits[g * 32 +: 32] = {nest_r, left_r, right_r, pair_r, arst_r};
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y_if_o <= 40'h0;
        else        y_if_o <= if_bits;
    end

    always @(posedge clk) begin
        y_for_o <= for_bits;
    end
endmodule
