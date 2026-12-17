// Longest static prefixes (LRM 9.2.2.2): different fields of one struct are written by different
// always_comb blocks, each reading the other's field, in either source order; a struct and an
// unpacked array are written field by field in one block and read whole.
// A struct is one variable to the simulator: these lint warnings are about that, not the design.
/* verilator lint_off MULTIDRIVEN */
/* verilator lint_off ALWCOMBORDER */
/* verilator lint_off UNOPTFLAT */
module comb_prefix_struct_two_blocks_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [3:0] a,
    output logic [7:0] q_1,
    output logic [7:0] q_2,
    output logic [7:0] q_3
);
    typedef struct { logic [3:0] hi; logic [3:0] lo; } pair_t;
    typedef struct packed { logic [3:0] hi; logic [3:0] lo; } pk_t;
    pair_t s1, s2;
    pk_t   p;
    logic [3:0] arr [2];
    logic [7:0] y1, y2, y3;

    always_comb s1.lo = a;                       // block A of s1
    always_comb begin s1.hi = s1.lo + 4'd1; end  // block B reads A's field
    assign y1 = {s1.hi, s1.lo};

    always_comb begin s2.hi = a ^ 4'h5; end      // the reader's field is written by a LATER block
    always_comb s2.lo = s2.hi + 4'd2;
    assign y2 = {s2.hi, s2.lo};

    always_comb begin
        p.hi = a;
        p.lo = ~a;
        arr[0] = p.hi;
        arr[1] = p.lo + 4'd1;
        y3 = p ^ {arr[1], arr[0]};               // whole read of a packed struct
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q_1 <= 8'h00;
        else        q_1 <= y1;
    always_ff @(posedge clk) begin
        q_2 <= y2;
        q_3 <= y3;
    end
endmodule
