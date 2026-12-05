// Cases whose items cover every selector value need no default: the combinational targets have
// no earlier value and no latch, and the MUX has no default arm.

module case_full_coverage (
    input  wire        clk,
    input  wire        rst_n,
    input  wire  [1:0] sel2,
    input  wire  [2:0] sel3,
    input  wire  [7:0] a,
    input  wire  [7:0] b,
    input  wire  [7:0] c,
    input  wire  [7:0] d,
    output logic [7:0] y_q,
    output logic [7:0] z_q,
    output logic [7:0] w_q
);
    logic [7:0] y, z;

    always_comb begin
        case (sel2)
            2'd0: y = a;
            2'd1: y = b;
            2'd2: y = c;
            2'd3: y = d;
        endcase
    end

    always_comb begin
        casez (sel3)
            3'b1??: z = a ^ b;
            3'b01?: z = c;
            3'b001: z = d;
            3'b000: z = 8'h42;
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

    always_ff @(posedge clk) w_q <= y ^ z;
endmodule
