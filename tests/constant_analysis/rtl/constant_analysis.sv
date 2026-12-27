module constant_analysis (
    input logic clk, rst_n,
    input logic [7:0] data,
    output logic [31:0] q_bits, q_pattern, q_unused, q_formal, q_call
);
    typedef struct packed { logic [3:0] h, l; } even_t;
    typedef struct packed { logic [1:0] h; logic [5:0] l; } uneven_t;

    logic [7:0] s, arr [4];
    even_t ps;
    assign s = data;
    assign ps = data;
    assign arr = '{data, data, data, data};

    function automatic even_t wrap(input logic [7:0] x);
        return x;
    endfunction

    // $bits of signals, selects, members and calls
    localparam int B0 = $bits(s);
    localparam int B1 = $bits(arr[s[1:0]]);
    localparam int B2 = $bits(s[s[2:0] +: 2]);
    localparam int B3 = $bits(ps.h);
    localparam int B4 = $bits(wrap(s));
    localparam int B5 = $high(arr);

    // one default item against targets of different layouts
    localparam even_t P = 1 ? (0 ? '{default: '0} : '{default: 1}) : '{default: 0};
    localparam uneven_t Q = 1 ? (0 ? '{default: '0} : '{default: 1}) : '{default: 0};

    // unused operands without a type
    localparam int W = 0;
    localparam logic U0 = (W > 0) && 1.5;
    localparam logic U1 = (W == 0) || 2.5;

    function automatic logic [7:0] pick(input logic [2:0] n, input logic [7:0] v);
        return {5'b0, (n > 3'd2) && v[0], (n != 3'd0) ? v[n] : v[0], v[n]};
    endfunction

    function automatic int checked(input logic [7:0] x);
        return int'(x) + $high(x) + (x inside {[8'd2 : 8'd5], 8'd9});
    endfunction

    function automatic logic [7:0] asserted(input logic [7:0] x);
        assert (x == x);
        return x + 8'd1;
    endfunction

    localparam int C = checked(8'd4);

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_bits <= '0;
            q_pattern <= '0;
        end else begin
            q_bits <= {4'(B0), 4'(B1), 4'(B2), 4'(B3), 4'(B4), 4'(B5), 8'(data)};
            q_pattern <= {P, Q, data, data};
        end

    always_ff @(posedge clk) begin
        q_unused <= {U0, U1, 22'b0, data};
        q_formal <= {pick(3'd5, data), pick(3'd0, data), pick(data[2:0], data), data};
        q_call <= {16'(C), 8'(checked(8'd9)), asserted(8'd6)};
    end
endmodule
