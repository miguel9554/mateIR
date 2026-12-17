// Assertions are skipped with a warning: concurrent and immediate (deferred #0 / final), labelled
// or not, as module items, in generate blocks, in procedural blocks (as a statement, an if / case /
// loop body or a sole body) and in functions / tasks. The logic around them must be unaffected: no
// reads (the names in them are never looked up), no writes, no nodes. The testbench keeps every
// assertion true. tests/check_assertion_warnings.py checks the exact warning list.
package assert_pkg;
    function automatic logic [7:0] p_inc(input logic [7:0] a);
        assert (a == a) else $error("p_inc");
        return a + 8'd1;
    endfunction
endpackage

// One macro use is two assertions at the same source location: two warnings.
`define TWO_PROPS(c) assert property (@(posedge clk) c); assume property (@(posedge clk) c)

module assert_skip (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] q_async,
    output logic [7:0] q_plain,
    output logic [7:0] q_ycomb,
    output logic [7:0] q_yfunc,
    output logic [7:0] q_oh,
    output logic [7:0] q_if,
    output logic [7:0] q_ctl
);
    logic [7:0] t, u, v, y_comb, y_func, z_ctl, oh_out;
    logic [1:0][3:0] oh;
    logic [1:0] en;

    function automatic logic [7:0] f_inc(input logic [7:0] a);
        logic [7:0] r;
        assert (a == a) else $error("f_inc");
        r = a + 8'd1;
        return r;
    endfunction

    task automatic t_dbl(input logic [7:0] a, output logic [7:0] o);
        assert (a == a) $display("t_dbl ok"); else $warning("t_dbl");
        o = a << 1;
    endtask

    // Module items.
    assert property (@(posedge clk) disable iff (!rst_n) q_async == q_async) else $error("m1");
    p_lbl: assert property (@(posedge clk) 1'b1) else begin $error("m2"); $stop(); end
    p_pass: assert property (@(posedge clk) 1'b1) $display("pass"); else $info("fail");
    assume property (@(posedge clk) 1'b1);
    c_lbl: cover property (@(posedge clk) q_plain == q_plain) $display("covered");
    restrict property (@(posedge clk) 1'b1);
    assert #0 (1'b1) else $error("m4");
    i_lbl: assert #0 (1'b1) else $error("m4");
    assert final (1'b1) else $fatal(1, "m5");
    f_lbl: assert final (1'b1) else $fatal(1, "m6");
    `TWO_PROPS(1'b1);

    assign en = d[7:6];

    // Generate blocks.
    for (genvar i = 0; i < 2; i++) begin : g_oh
        assign oh[i] = en[i] ? (4'd1 << d[2*i +: 2]) : 4'd0;
        assert final ($onehot0(oh[i])) else $fatal(1, "oh %0d", i);
        g_lbl: assert final ($onehot0(oh[i])) else $fatal(1, "oh %0d", i);
        assert property (@(posedge clk) $onehot0(oh[i])) else $error("g");
    end
    if (1) begin : g_if
        assert property (@(posedge clk) 1'b1) else $error("g_if");
        assert #0 (1'b1) else $error("g_if");
    end

    assign oh_out = {oh[1], oh[0]};

    // Procedural blocks: the assertions read names that are not assigned yet.
    // verilator lint_off ALWCOMBORDER
    always_comb begin
        assert (u == u) else $error("u read before assigned");
        assert #0 (t == t) else $error("t read before assigned");
        t = d ^ 8'h5a;
        u = assert_pkg::p_inc(f_inc(t));
        t_dbl(u, v);
        y_comb = u + v;
        assert (y_comb == y_comb) else begin $error("y"); $fatal(1, "y"); end
    end
    // verilator lint_on ALWCOMBORDER

    // Assertions as an if arm, a case item and a loop body; a sole always_comb body.
    always_comb begin
        z_ctl = d;
        if (d[0]) assert (1'b1) else $error("arm");
        else z_ctl = d + 8'd1;
        case (d[3:2])
            2'd0:    assert (1'b1) else $error("item");
            2'd1:    z_ctl = ~d;
            default: ;
        endcase
        for (int k = 0; k < 2; k++) assert (k == k) else $error("loop");
    end

    always_comb assert (d == d) else $error("sole always_comb");

    always_comb begin
        if (d[0]) begin
            assert (1'b1) else $error("arm");
            y_func = f_inc(d);
        end else begin
            y_func = d;
        end
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            q_async <= 8'd0;
            q_ycomb <= 8'd0;
            q_oh    <= 8'd0;
        end else begin
            assert (q_async == q_async) else $error("q");
            q_async <= y_comb + 8'd3;
            q_ycomb <= y_comb;
            q_oh    <= oh_out;
        end
    end

    always_ff @(posedge clk) begin
        // `if (c) assert (x); else s;`: the `;` is a null statement that ends the action block, so
        // the else binds to the if (slang, mate); Verilator binds it to the assertion instead.
        // The assertion's own else clause below makes the second else the if's for both.
        if (d[1]) assert (q_plain == q_plain) else $error("q_if"); else q_if <= d;
        q_plain <= q_async ^ y_func ^ oh_out;
        q_yfunc <= y_func;
        q_ctl   <= z_ctl;
    end

    always_ff @(posedge clk) assert (d == d) else $error("sole always_ff");
    always @(posedge clk) assert (d == d) else $error("sole always");
endmodule
