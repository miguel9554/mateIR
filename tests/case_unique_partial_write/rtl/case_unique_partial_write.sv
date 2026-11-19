// unique / priority case without a default item, whose arms write only part of a target that an
// earlier statement already drove. The no-match value is X only over the bits the arms write;
// the other bits keep the earlier value. The TB drives sel over matching values only.

module case_unique_partial_write (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [1:0] sel,
    input  wire       a,
    input  wire       b,
    input  wire [3:0] hi,
    input  wire [3:0] lo,
    output logic [7:0] y_unique,
    output logic [7:0] y_priority,
    output logic [7:0] y_split
);
    // Whole baseline, arms write bit 0 only.
    always_comb begin
        y_unique = 8'hA5;
        unique case (sel)
            2'd0: y_unique[0] = a;
            2'd1: y_unique[0] = b;
        endcase
    end

    // Same under priority case, with an arm that writes nothing else.
    always_comb begin
        y_priority = 8'h5A;
        priority case (sel)
            2'd0: y_priority[2] = a;
            2'd1: y_priority[2] = b;
        endcase
    end

    // Split baseline, arms write bit 1 only.
    always_comb begin
        y_split[7:4] = hi;
        y_split[3:0] = lo;
        unique case (sel)
            2'd0: y_split[1] = a;
            2'd1: y_split[1] = b;
        endcase
    end
endmodule
