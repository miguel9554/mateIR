// Unpacked (plain "typedef struct") structs: member access, whole-struct copy, assignment
// patterns, nesting, arrays of structs, flops with and without async reset, module ports,
// function arguments and returns.
typedef struct {
    logic [7:0] x;
    logic [3:0] y;
} pair_t;

typedef struct {
    pair_t      p;
    logic       z;
} outer_t;

// Flop with async reset whose input and output ports are unpacked structs.
module unpacked_struct_stage (
    input  logic  clk,
    input  logic  rst_n,
    input  pair_t i,
    output pair_t o
);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) o <= '{x: 8'h00, y: 4'h0};
        else        o <= '{x: i.x + 8'h01, y: i.y ^ 4'h5};
    end
endmodule

module unpacked_struct_ops (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [1:0]  sel,
    input  logic        en,
    input  logic [7:0]  a,
    input  logic [3:0]  b,
    output logic [11:0] o_stage,
    output logic [11:0] o_copy_arst,
    output logic [11:0] o_copy_norst,
    output logic [12:0] o_nested,
    output logic [11:0] o_arr0,
    output logic [11:0] o_arr1,
    output logic [11:0] o_func
);
    function automatic pair_t swap_pair(pair_t v, logic [3:0] add);
        pair_t r;
        r.x = {4'h0, v.y} + {4'h0, add};
        r.y = v.x[3:0];
        return r;
    endfunction

    pair_t in_pair, st_o;
    always_comb begin
        in_pair.x = a;
        in_pair.y = b;
    end

    unpacked_struct_stage u_stage (.clk(clk), .rst_n(rst_n), .i(in_pair), .o(st_o));
    assign o_stage = {st_o.x, st_o.y};

    // Whole-struct copy between same-type variables, flop with async reset.
    pair_t cp_a, cp_n;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) cp_a <= '{x: 8'hA5, y: 4'h3};
        else if (en) cp_a <= in_pair;
    end
    // Member-wise update, flop without reset.
    always_ff @(posedge clk) begin
        cp_n.x <= cp_a.x ^ a;
        cp_n.y <= cp_a.y + b;
    end
    assign o_copy_arst  = {cp_a.x, cp_a.y};
    assign o_copy_norst = {cp_n.x, cp_n.y};

    // Nested unpacked struct flops.
    outer_t ne_a, ne_n;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) ne_a <= '{p: '{x: 8'h11, y: 4'h2}, z: 1'b1};
        else begin
            ne_a.p <= in_pair;
            ne_a.z <= ~ne_a.z;
        end
    end
    always_ff @(posedge clk) begin
        ne_n <= ne_a;
    end
    assign o_nested = {ne_n.p.x, ne_n.p.y, ne_n.z};

    // Array of unpacked structs.
    pair_t arr_a [0:1];
    pair_t arr_n [0:1];
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            arr_a[0].x <= 8'h01;
            arr_a[0].y <= 4'h1;
            arr_a[1].x <= 8'h02;
            arr_a[1].y <= 4'h2;
        end else begin
            arr_a[0] <= in_pair;
            arr_a[1] <= arr_a[0];
        end
    end
    always_ff @(posedge clk) begin
        arr_n[0].x <= arr_a[1].x + a;
        arr_n[0].y <= arr_a[1].y;
        arr_n[1] <= arr_a[sel[0]];
    end
    assign o_arr0 = {arr_n[0].x, arr_n[0].y};
    assign o_arr1 = {arr_n[1].x, arr_n[1].y};

    // Function with struct argument and return value.
    pair_t fn_r;
    always_ff @(posedge clk) begin
        fn_r <= swap_pair(cp_a, b);
    end
    assign o_func = {fn_r.x, fn_r.y};
endmodule
