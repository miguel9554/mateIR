interface chc_if #(parameter int W = 5);
    logic [7:0] d;
    modport src(input d);
endinterface

module chc_sub(chc_if.src i[2], output logic [31:0] o);
    function automatic int f(input logic [7:0] n);
        return n + 1;
    endfunction
    int widths;
    always_comb begin
        widths = 0;
        if (i[1].W > 3) widths = i[0].W;
        for (int k = 0; k < i[0].W; k++) widths += k;
        widths += 32'((i[0].W)'(12'hfff)) + 100 / i[1].W + 32'(i[1].W[3]) + 32'(i[0].W[2:1]);
    end
    assign o = 32'(f(i[0].d) + f(i[1].d) / 4) ^ widths;
endmodule

package chc_pkg;
    parameter int Count = 7;
endpackage

// An interface array sized by an earlier port, which hides the imported name.
module chc_bits_sub import chc_pkg::*; (input logic [1:0] Count, chc_if.src i[$bits(Count)],
                                        output logic [7:0] o);
    assign o = i[0].d + 8'(i[1].W) + 8'(Count);
endmodule

// An interface array sized by an enum member of another port.
module chc_enum_sub(output enum logic [1:0] {One = 1, Two = 2} kind, chc_if.src i[Two],
                    output logic [7:0] o);
    assign kind = Two;
    assign o = i[1].d + 8'(i[0].W);
endmodule

module constant_hardware_calls (
    input logic clk, rst_n,
    input logic [7:0] data,
    output logic [31:0] q_const, q_mixed, q_iface, q_body
);
    typedef struct packed { logic [3:0] a, b; } pair_t;
    typedef union packed { logic [7:0] whole; pair_t half; } both_t;

    localparam int Table [4] = '{4, 8, 12, 16};
    localparam logic [3:0][7:0] Words = 32'h44332211;

    function automatic int scalar(input int n);
        return (n / 3) + (n % 3) + 2 ** n;
    endfunction

    function automatic int signed_ops(input int n);
        logic signed [7:0] s;
        s = 8'(n);
        return (s / 8'sd3) * 1000 + (s % 8'sd3) * 100 + (s ** 2) + (2 ** s);
    endfunction

    function automatic int narrow(input logic [3:0] n);
        logic [15:0] w;
        w = n * n / 3;
        return int'(w) + 32'(n ** 2) + (n + 4'd9) % 5;
    endfunction

    // Array reads at an index that is constant only in this call.
    function automatic int element(input int n);
        return Table[n] / 3 + Words[n] / 3;
    endfunction

    // A parameter declared after the call.
    function automatic int later(input int n);
        return n * Scale / 3;
    endfunction

    function automatic int mixed(input int n, input int x);
        return n / 3 + x;
    endfunction

    function automatic logic x_argument(input logic value);
        return value | 1'b1;
    endfunction

    function automatic logic [31:0] unpack(input logic [7:0] x);
        logic [3:0] hi, lo;
        both_t u;
        {hi, lo} = x;
        u.whole = x;
        return {8'(hi), 8'(lo), 8'(u.half.a), 8'(u.half.b)};
    endfunction

    assign q_const = 32'(scalar(5) + signed_ops(-7) + narrow(4'd13) + later(10) + element(2)
                         + 2 ** (Scale ? 3 : 4));
    localparam int Scale = 7;

    // Constant calls skip assertions (Verilator rejects them in a constant function).
    function automatic int asserted(input int n);
`ifndef VERILATOR
        assert (n > 100) else $error("skipped");
        assume (n > 100);
        cover (n > 100);
`endif
        return n + 1;
    endfunction
    localparam int Asserted = asserted(5);
    if (Asserted != 6) $fatal(1, "assertions in a constant function");

    // A negative exponent reads the whole base; a fill literal exponent is one bit.
    logic [3:0] negative_assign, negative_cast;
    assign negative_assign = 8'sd17 ** -8'sd1;
    assign negative_cast = 4'(8'sd16 ** -8'sd1);

    chc_if #(.W(9)) i [2] ();
    assign i[0].d = data;
    assign i[1].d = ~data;

    logic [31:0] direct, from_port;
    logic [7:0] generated [2];
    function automatic logic [7:0] inc(input logic [7:0] n);
        return n + 8'd1;
    endfunction
    for (genvar g = 0; g < 2; g++) begin : gg
        assign generated[g] = inc(i[g].d) + 8'(i[g].W);
    end
    assign direct = 32'(i[0].d / 4) + 32'(i[1].d % 8);
    chc_sub sub(.i(i), .o(from_port));
    logic [7:0] from_enum_port;
    chc_enum_sub enum_sub(.kind(), .i(i), .o(from_enum_port));
    logic [7:0] from_bits_port;
    chc_bits_sub bits_sub(.Count(data[1:0]), .i(i), .o(from_bits_port));

    int loop_sum;
    always_comb begin
        loop_sum = 0;
        for (int k = 0; k < 6; ++k) loop_sum += k / 3 + k % 3 + 3 ** k;
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q_mixed <= '0;
        else q_mixed <= {16'(loop_sum), 8'(mixed(6, int'(data))), 6'(scalar(4)),
                         x_argument('x), data == 8'd100 / 3};

    always_ff @(posedge clk) begin
        q_iface <= direct ^ {from_port[15:0], generated[1], generated[0]} ^ {from_enum_port, from_bits_port, 16'd0};
        q_body <= unpack(data) ^ (data ? 32'd100 / 3 : 32'd5)
                  ^ {negative_assign, negative_cast, 8'(3 ** '1), 8'(3 ** (+'1)), 8'(i[1].W)};
    end
endmodule
