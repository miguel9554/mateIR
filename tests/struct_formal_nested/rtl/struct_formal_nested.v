module struct_formal_nested (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] in_a,
    input  wire [7:0] in_b,
    output logic [7:0] out_n,
    output logic [1:0] out_b
);

    typedef struct packed {
        logic [1:0] a;
        logic [1:0] b;
    } in_t;

    typedef struct packed {
        in_t        p;
        logic [3:0] q;
    } out_t;

    function automatic logic [1:0] get_pb(input out_t s);
        return s.p.b;
    endfunction

    function automatic out_t remix(input out_t s);
        out_t r;
        r.p = s.p;
        r.p.a = s.p.b;
        r.q = ~s.q;
        return r;
    endfunction

    out_t x, y;
    assign x = in_a;
    assign y = remix(x);

    logic [1:0] b_c;
    assign b_c = get_pb(remix(in_b));
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            out_n <= '0;
        end else begin
            out_n <= y;
        end
    end
    always_ff @(posedge clk) begin
        out_b <= b_c;
    end

endmodule
