// casez items in source order where a specific item comes before a general one that overlaps
// it: the general item keeps only the values the earlier items leave (first match). The second
// casez matches a 4-bit leaf against 8-bit patterns: a pattern that cares a 1 above bit 3 never
// matches and is dropped; one that cares only 0s there is narrowed to the leaf.

module casez_first_match (
    input  wire        clk,
    input  wire        rst_n,
    input  wire  [7:0] op,
    input  wire  [3:0] n4,
    input  wire  [7:0] d,
    output logic [7:0] y_q,
    output logic [7:0] z_q,
    output logic [7:0] w_q
);
    logic [7:0] y, z;

    always_comb begin
        casez (op)
            8'b0001_0011: y = 8'h01;
            8'b???1_0011: y = d;
            8'b????_??11: y = ~d;
            8'b1???_????: y = 8'h04;
            8'b0001_0011: y = 8'hff;  // never selected: every value is claimed earlier
            default:      y = 8'h00;
        endcase
    end

    always_comb begin
        casez (n4)
            8'b1???_????: z = 8'hee;
            8'b0000_1??1: z = d;
            8'b0000_01??: z = ~d;
            default:      z = 8'h10;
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
