module struct_formal_member_read (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] in_a,
    input  wire [7:0] in_b,
    output logic [3:0] out_lo,
    output logic [7:0] out_swap,
    output logic [7:0] out_mux
);

    typedef struct packed {
        logic [3:0] hi;
        logic [3:0] lo;
    } nib_t;

    function automatic logic [3:0] get_lo(input nib_t s);
        return s.lo;
    endfunction

    function automatic logic [7:0] swap(input nib_t s);
        return {s.lo, s.hi};
    endfunction

    // ?: on struct formals
    function automatic logic [7:0] pick(input nib_t a, input nib_t b, input logic c);
        nib_t r;
        r = c ? a : b;
        return {r.hi, r.lo};
    endfunction

    nib_t x;
    assign x = in_a;

    logic [3:0] lo_c;
    logic [7:0] swap_c, mux_c;
    assign lo_c = get_lo(x);
    assign swap_c = swap(in_b);
    assign mux_c = pick(x, in_b, in_a[0]);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            out_lo <= '0;
        end else begin
            out_lo <= lo_c;
        end
    end
    always_ff @(posedge clk) begin
        out_swap <= swap_c;
        out_mux <= mux_c;
    end

endmodule
