// A case whose 32 items each write one byte of a 256-bit flop: one MUX for the whole flop, each
// arm a CONCAT of the written byte and the 31 held bytes (wide-target measurement, C5).
// s_q is the same with an async reset to a nonzero 256-bit pattern (one reset part wider than
// 64 bits); w_q is a 100-bit async-reset flop written fully in one item and partially, across
// the 64-bit word boundary, in another.

module case_wide_target_bytes (
    input  wire          clk,
    input  wire          rst_n,
    input  wire    [4:0] a,
    input  wire    [7:0] d,
    output logic [255:0] r_q,
    output logic   [7:0] t_q,
    output logic [255:0] s_q,
    output logic  [99:0] w_q
);
    // No reset.
    always_ff @(posedge clk) begin
        case (a)
            5'd0:  r_q[8*0  +: 8] <= d;
            5'd1:  r_q[8*1  +: 8] <= d;
            5'd2:  r_q[8*2  +: 8] <= d;
            5'd3:  r_q[8*3  +: 8] <= d;
            5'd4:  r_q[8*4  +: 8] <= d;
            5'd5:  r_q[8*5  +: 8] <= d;
            5'd6:  r_q[8*6  +: 8] <= d;
            5'd7:  r_q[8*7  +: 8] <= d;
            5'd8:  r_q[8*8  +: 8] <= d;
            5'd9:  r_q[8*9  +: 8] <= d;
            5'd10: r_q[8*10 +: 8] <= d;
            5'd11: r_q[8*11 +: 8] <= d;
            5'd12: r_q[8*12 +: 8] <= d;
            5'd13: r_q[8*13 +: 8] <= d;
            5'd14: r_q[8*14 +: 8] <= d;
            5'd15: r_q[8*15 +: 8] <= d;
            5'd16: r_q[8*16 +: 8] <= d;
            5'd17: r_q[8*17 +: 8] <= d;
            5'd18: r_q[8*18 +: 8] <= d;
            5'd19: r_q[8*19 +: 8] <= d;
            5'd20: r_q[8*20 +: 8] <= d;
            5'd21: r_q[8*21 +: 8] <= d;
            5'd22: r_q[8*22 +: 8] <= d;
            5'd23: r_q[8*23 +: 8] <= d;
            5'd24: r_q[8*24 +: 8] <= d;
            5'd25: r_q[8*25 +: 8] <= d;
            5'd26: r_q[8*26 +: 8] <= d;
            5'd27: r_q[8*27 +: 8] <= d;
            5'd28: r_q[8*28 +: 8] <= d;
            5'd29: r_q[8*29 +: 8] <= d;
            5'd30: r_q[8*30 +: 8] <= d;
            5'd31: r_q[8*31 +: 8] <= d;
        endcase
    end

    // Async reset.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) t_q <= 8'h00;
        else t_q <= d ^ {3'b000, a};
    end

    // Async reset to a nonzero 256-bit pattern, partially written by a 32-item case.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) s_q <= 256'h0123_4567_89AB_CDEF_FEDC_BA98_7654_3210_DEAD_BEEF_CAFE_F00D_A5A5_5A5A_1357_9BDF;
        else case (a)
            5'd0:  s_q[8*0  +: 8] <= d;
            5'd1:  s_q[8*1  +: 8] <= d;
            5'd2:  s_q[8*2  +: 8] <= d;
            5'd3:  s_q[8*3  +: 8] <= d;
            5'd4:  s_q[8*4  +: 8] <= d;
            5'd5:  s_q[8*5  +: 8] <= d;
            5'd6:  s_q[8*6  +: 8] <= d;
            5'd7:  s_q[8*7  +: 8] <= d;
            5'd8:  s_q[8*8  +: 8] <= d;
            5'd9:  s_q[8*9  +: 8] <= d;
            5'd10: s_q[8*10 +: 8] <= d;
            5'd11: s_q[8*11 +: 8] <= d;
            5'd12: s_q[8*12 +: 8] <= d;
            5'd13: s_q[8*13 +: 8] <= d;
            5'd14: s_q[8*14 +: 8] <= d;
            5'd15: s_q[8*15 +: 8] <= d;
            5'd16: s_q[8*16 +: 8] <= d;
            5'd17: s_q[8*17 +: 8] <= d;
            5'd18: s_q[8*18 +: 8] <= d;
            5'd19: s_q[8*19 +: 8] <= d;
            5'd20: s_q[8*20 +: 8] <= d;
            5'd21: s_q[8*21 +: 8] <= d;
            5'd22: s_q[8*22 +: 8] <= d;
            5'd23: s_q[8*23 +: 8] <= d;
            5'd24: s_q[8*24 +: 8] <= d;
            5'd25: s_q[8*25 +: 8] <= d;
            5'd26: s_q[8*26 +: 8] <= d;
            5'd27: s_q[8*27 +: 8] <= d;
            5'd28: s_q[8*28 +: 8] <= d;
            5'd29: s_q[8*29 +: 8] <= d;
            5'd30: s_q[8*30 +: 8] <= d;
            5'd31: s_q[8*31 +: 8] <= d;
        endcase
    end

    // Async reset of a 100-bit flop: full write in one item, partial write in another.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) w_q <= 100'hF_EDCB_A987_6543_2101_2345_6789;
        else case (a[1:0])
            2'd0: w_q <= {d[3:0], {12{d}}};
            2'd1: w_q[60 +: 8] <= d;
            default: ;
        endcase
    end
endmodule
