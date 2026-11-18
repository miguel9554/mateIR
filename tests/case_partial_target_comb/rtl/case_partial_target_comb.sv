// A case that writes part of a seeded combinational target lowers to one MUX per target: every
// arm carries the whole target value in its branch (written slices plus the earlier value).

module case_partial_target_comb (
    input  wire        clk,
    input  wire        rst_n,
    input  wire  [1:0] sel,
    input  wire  [1:0] sub,
    input  wire        en,
    input  wire  [3:0] d,
    input  wire  [7:0] w,
    output logic [7:0] y_q,
    output logic [7:0] z_q,
    output logic [7:0] v_q,
    output logic [7:0] u_q
);
    logic [7:0] y, z, v, u;

    // Seeded by a whole write; branches write different slices.
    always_comb begin
        y = w;
        case (sel)
            2'd0: y[3:0] = d;
            2'd1: y[7:4] = d;
            2'd2: begin y[1:0] = d[1:0]; y[7:6] = d[3:2]; end
            default: ;
        endcase
    end

    // Nested cases with partial writes at both levels.
    always_comb begin
        z = 8'h00;
        case (sel)
            2'd0: case (sub)
                2'd0: z[3:0] = d;
                2'd1: z[5:2] = ~d;
                default: z[7] = d[0];
            endcase
            2'd1: begin
                z[7:4] = d;
                case (sub)
                    2'd3: z[0] = en;
                    default: ;
                endcase
            end
            default: z = w;
        endcase
    end

    // A case inside if/else.
    always_comb begin
        v = {w[3:0], d};
        if (en) begin
            case (sub)
                2'd0: v[3:0] = w[7:4];
                2'd1: v[6:2] = {d, en};
                default: v[7] = sub[0];
            endcase
        end else begin
            v[1:0] = sel;
        end
    end

    // Seeded by partial writes that cover every bit.
    always_comb begin
        u[7:4] = d;
        u[3:0] = w[3:0];
        case (sub)
            2'd0: u[2:1] = sel;
            2'd2: u[7] = en;
            default: ;
        endcase
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            y_q <= 8'h00;
            z_q <= 8'h00;
        end else begin
            y_q <= y;
            z_q <= z;
        end
    end

    always_ff @(posedge clk) begin
        v_q <= v;
        u_q <= u;
    end
endmodule
