package const_function_module_pkg;
    typedef struct packed { int num_rules; logic [7:0] base; } config_t;
    localparam int Step = 1;
    localparam int Shadow = 12;

    function automatic int package_shadow();
        return Shadow;
    endfunction

    function automatic config_t make_config(input int count);
        return '{num_rules: count, base: 8'd10};
    endfunction
endpackage

module const_function_module_child #(
    parameter int W = 2,
    parameter int Expected = 4,
    parameter int Header = header_value(W),
    parameter int IdMap [0:3][0:1] = '{'{0, 7}, '{1, 8}, '{2, 9}, '{3, 10}}
) (
    input logic clk,
    output logic [header_value(8)-1:0] value_o
);
    import const_function_module_pkg::*;

    localparam config_t AxiOut = make_config(W);
    localparam config_t RegOut = make_config(2);
    typedef struct packed { logic [7:0] address; } addr_rule_t;

    function automatic addr_rule_t [AxiOut.num_rules-1:0] gen_axi_map();
        addr_rule_t [AxiOut.num_rules-1:0] ret;
        for (int i = 0; i < AxiOut.num_rules; ++i)
            ret[i] = '{address: AxiOut.base + 8'(i)};
        return ret;
    endfunction

    function automatic addr_rule_t [RegOut.num_rules-1:0] gen_reg_map();
        addr_rule_t [RegOut.num_rules-1:0] ret;
        for (int i = 0; i < RegOut.num_rules; ++i)
            ret[i] = '{address: RegOut.base + 8'(2*i)};
        return ret;
    endfunction

    function automatic int map_slv_ids();
        int result = 0;
        for (int i = 0; i < 2**W; ++i)
            result += IdMap[i][1] % 5;
        return result;
    endfunction

    function int unsigned max_size(input int unsigned a, b);
        return a > b ? a : b;
    endfunction

    localparam addr_rule_t [AxiOut.num_rules-1:0] AxiMap = gen_axi_map();
    localparam addr_rule_t [RegOut.num_rules-1:0] RegMap = gen_reg_map();
    localparam int IdSum = map_slv_ids();
    localparam int Size = max_size(3, 5);
    localparam int Forward = header_value(4);
    parameter int Body = header_value(1);
    typedef struct packed { logic [max_size(2, 3)-1:0] payload; } payload_t;
    typedef enum logic [3:0] { Selected = header_value(6) } selected_t;
    logic [max_size(1, 3)-1:0] generated;

    function automatic int header_value(input int x);
        return x + Step;
    endfunction

    function automatic logic [W-1:0] echo(input logic [W-1:0] x);
        return x;
    endfunction
    localparam int Echo = 32'(echo('1));

    if (AxiMap[0].address != 8'd10) $fatal(1, "AxiMap first rule");
    if (W == 2) begin : check_axi_map
        if (AxiMap[1].address != 8'd11) $fatal(1, "AxiMap second rule");
    end
    if (RegMap[0].address != 8'd10 || RegMap[1].address != 8'd12) $fatal(1, "RegMap");
    if (IdSum != 5 && W == 1) $fatal(1, "IdSum W=1");
    if (IdSum != 9 && W == 2) $fatal(1, "IdSum W=2");
    if (Header != 2 && W == 1) $fatal(1, "Header W=1");
    if (Header != 3 && W == 2) $fatal(1, "Header W=2");
    if (Echo != 1 && W == 1) $fatal(1, "Echo W=1");
    if (Echo != 3 && W == 2) $fatal(1, "Echo W=2");
    if (Size != 5 || Forward != 5 || Body != 2 || Selected != 7 || $bits(payload_t) != 3)
        $fatal(1, "type and enum constants");
    if (Expected != 4) $fatal(1, "parent override");
    if (header_value(0) != 1) $fatal(1, "generate condition");
    for (genvar i = 0; i < header_value(2); ++i) begin : gen_bits
        assign generated[i] = 1'b1;
    end

    always_ff @(posedge clk)
        value_o <= 9'(AxiMap[0].address) + 9'(AxiMap[W-1].address) +
                   9'(RegMap[0].address) + 9'(RegMap[1].address) + 9'(IdSum) +
                   9'(Header + Size + Forward + Body + Echo + Expected) +
                   9'(Selected) + 9'(generated) + 9'($bits(payload_t));
endmodule

module const_function_module (
    input logic clk,
    input logic rst_n,
    output logic [8:0] small_o,
    output logic [8:0] large_o,
    output logic [55:0] shadow_o
);
    localparam int Shadow = 4;

    function automatic int module_shadow();
        return Shadow;
    endfunction

    function automatic int combine(input int declared_value, caller_value);
        return 10 * declared_value + caller_value;
    endfunction

    if (const_function_module_pkg::package_shadow() != 12)
        $fatal(1, "package function must see package Shadow");

    logic [6:0][7:0] shadow_values;
    if (1) begin : g_if
        localparam int Shadow = 8;
        localparam int K = module_shadow();
        localparam int Nested = combine(module_shadow(), Shadow);
        localparam int Pkg = const_function_module_pkg::package_shadow();
        if (module_shadow() != 4) $fatal(1, "generate-if shadowing");
        assign shadow_values[0] = 8'(K);
        assign shadow_values[1] = 8'(Nested);
        assign shadow_values[2] = 8'(Pkg);
    end
    for (genvar i = 0; i < 2; ++i) begin : g_localparam
        localparam int Shadow = 8 + i;
        localparam int K = module_shadow();
        if (module_shadow() != 4) $fatal(1, "generate-for localparam shadowing");
        assign shadow_values[3+i] = 8'(K);
    end
    for (genvar Shadow = 0; Shadow < 2; ++Shadow) begin : g_genvar
        localparam int K = module_shadow();
        if (module_shadow() != 4) $fatal(1, "genvar shadowing");
        assign shadow_values[5+Shadow] = 8'(K);
    end

    function automatic int expected_value(input int x);
        return x + 1;
    endfunction
    logic [8:0] small_value, large_value;
    const_function_module_child #(.W(1), .Expected(expected_value(3))) small_instance
        (.clk, .value_o(small_value));
    const_function_module_child large_instance (.clk, .value_o(large_value));

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) small_o <= '0;
        else small_o <= small_value;
    always_ff @(posedge clk) large_o <= large_value;
    always_ff @(posedge clk) shadow_o <= shadow_values;
endmodule
