// A case that writes part of a flop lowers to one MUX per flop: every arm carries the whole
// flop value in its branch (written slices plus the held .q bits).

module case_partial_target_flop (
    input  wire        clk,
    input  wire        rst_n,
    input  wire  [1:0] sel,
    input  wire  [1:0] sub,
    input  wire        en,
    input  wire  [3:0] d,
    input  wire  [7:0] w,
    output logic [7:0] a_q,
    output logic [7:0] b_q,
    output logic [11:0] c_q,
    output logic [7:0] e_q
);
    // Branches write different slices; the default writes the whole flop. Async reset.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) a_q <= 8'h00;
        else case (sel)
            2'd0: a_q[3:0] <= d;
            2'd1: a_q[7:4] <= d;
            2'd2: begin a_q[1:0] <= d[1:0]; a_q[7:6] <= d[3:2]; end
            default: a_q <= w;
        endcase
    end

    // Nested cases with partial writes at both levels. No reset.
    always_ff @(posedge clk) begin
        case (sel)
            2'd0: case (sub)
                2'd0: b_q[3:0] <= d;
                2'd1: b_q[5:2] <= ~d;
                default: b_q[7] <= d[0];
            endcase
            2'd1: begin
                b_q[7:4] <= d;
                case (sub)
                    2'd3: b_q[0] <= en;
                    default: ;
                endcase
            end
            2'd2: b_q <= w ^ {d, d};
            default: ;
        endcase
    end

    // A case inside if/else. Async reset.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) c_q <= 12'h000;
        else if (en) begin
            case (sub)
                2'd0: c_q[3:0] <= d;
                2'd1: c_q[7:4] <= d;
                2'd2: c_q[11:8] <= d;
                default: c_q[5:2] <= w[3:0];
            endcase
        end else begin
            c_q[11:10] <= sel;
        end
    end

    // The case writes only e_q[3:0]; e_q[7:4] is written before it under an if. No reset.
    always_ff @(posedge clk) begin
        if (en) e_q[7:4] <= w[3:0];
        case (sel)
            2'd0: e_q[3:0] <= d;
            2'd1: e_q[3:0] <= w[7:4];
            2'd3: e_q[1:0] <= sub;
            default: ;
        endcase
    end
endmodule
