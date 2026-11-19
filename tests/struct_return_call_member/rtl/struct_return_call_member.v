module struct_return_call_member (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] in_a,
    input  wire [7:0] in_b,
    output logic [3:0] out_lo,
    output logic [7:0] out_s2,
    output logic [7:0] out_impl
);

    typedef struct packed {
        logic [3:0] hi;
        logic [3:0] lo;
    } nib_t;

    function automatic nib_t swap(input nib_t s);
        nib_t r;
        r.hi = s.lo;
        r.lo = s.hi;
        return r;
    endfunction

    // implicit return variable, assigned member-wise
    function automatic nib_t inc(input nib_t s);
        inc.hi = s.hi + 4'd1;
        inc.lo = s.lo;
    endfunction

    nib_t s1, s2, s3;
    assign s1 = in_a;
    assign s2 = swap(s1);
    assign s3 = inc(swap(in_b));

    logic [3:0] lo_c;
    assign lo_c = swap(s1).lo;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            out_lo <= '0;
        end else begin
            out_lo <= lo_c;
        end
    end
    always_ff @(posedge clk) begin
        out_s2 <= s2;
        out_impl <= s3;
    end

endmodule
