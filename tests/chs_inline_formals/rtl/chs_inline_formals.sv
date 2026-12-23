module chs_inline_formals (
    input logic clk, rst_n,
    input logic [7:0] a, b, input logic sel, output logic [31:0] y, z
);
    typedef struct packed { int unsigned a, b; } config_t;
    localparam config_t CFG = '{a: 5, b: 12};

    function automatic int unsigned scale(config_t cfg);
        return cfg.a * cfg.b / 3;
    endfunction

    function automatic int unsigned count(int unsigned n, logic [7:0] data);
        int unsigned sum;
        sum = 0;
        if (n != 0) n = n + 1;
        for (int i = 0; i < n; i++) sum = sum + 32'(data) + 32'(i);
        return sum + n / 3;
    endfunction

    function automatic int unsigned nested(config_t cfg, logic [7:0] data);
        int unsigned sum;
        sum = 0;
        for (int i = 0; i < cfg.a; i++) sum = sum + 32'(data);
        return sum + count(cfg.a + 1, data);
    endfunction

    function automatic int unsigned overwrite(int unsigned n, logic [7:0] data);
        n = 32'(data);
        return n / 4;
    endfunction

    function automatic int unsigned conditional_write(int unsigned n, logic sel, logic [7:0] data);
        if (sel) n = 32'(data);
        return n % 4;
    endfunction

    function automatic int unsigned overwrite_member(config_t cfg, logic [7:0] data);
        cfg.a = 32'(data);
        return cfg.a / 4 + cfg.b / 3;
    endfunction

    function automatic int add_formal(int n, logic [7:0] data);
        int sum;
        sum = 0;
        n += 2;
        for (int i = 0; i < n; i++) sum = sum + 32'(data);
        return sum + n / 3;
    endfunction

    function automatic int subtract_formal(int n, logic [7:0] data);
        n -= 1;
        if (n == 1) return 77;
        return 32'(data);
    endfunction

    function automatic int add_runtime_formal(int n, logic [7:0] data);
        n = 32'(data);
        n += 4;
        if (n == 4) return 77;
        return n;
    endfunction

    function automatic int unsigned add_member(config_t cfg);
        cfg.a += 2;
        return cfg.a / 3;
    endfunction

    wire [31:0] result = scale(CFG) + nested(CFG, a) +
                         overwrite(36, b) + conditional_write(5, sel, b) +
                         overwrite_member(CFG, a) + scale(config_t'{a: 2 + 3, b: 12});
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) y <= '0;
        else y <= result;
    end
    always_ff @(posedge clk) begin
        z <= {8'(add_formal(4, a)), 8'(subtract_formal(4, a)),
              8'(add_runtime_formal(4, b)), 8'(add_member(CFG))};
    end
endmodule
