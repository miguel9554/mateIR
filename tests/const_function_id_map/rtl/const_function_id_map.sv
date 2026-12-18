package const_function_id_map_pkg;
    typedef logic [1:0] lane_t;
    typedef struct packed { int count; logic [2:0][1:0] lanes; } map_t;
    function automatic map_t gen_cva6_id_map(input int mode);
        lane_t ids [0:2] = '{2, 1, 3};
        case (mode)
            1: return '{count: 3, lanes: '{ids[0], ids[1], ids[2]}};
            default: return '{count: 0, lanes: '{3{2'd0}}};
        endcase
    endfunction
    localparam map_t Map = gen_cva6_id_map(1);
    localparam map_t Empty = gen_cva6_id_map(0);
    localparam int K = Map.count + 32'(Map.lanes[2]) + 32'(Map.lanes[1])
                     + 32'(Map.lanes[0]) + Empty.count + 32'(Empty.lanes);
endpackage

module const_function_id_map (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_id_map_pkg::*;
    if (K != 9) $fatal(1, "expected 9, got %0d", K);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= K;
    end
    always_ff @(posedge clk) runtime_o <= 32'(x) + K;
endmodule
