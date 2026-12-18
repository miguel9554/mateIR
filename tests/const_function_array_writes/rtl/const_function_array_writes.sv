/* verilator lint_off ASCRANGE */
package const_function_array_writes_pkg;
    localparam int N = 3;
    localparam int OFF = 1;
    localparam int IdMap [0:N-1][0:1] = '{'{3, 9}, '{0, 2}, '{2, 7}};

    function automatic logic [0:3][3:0] map_slv_ids(input logic [3:0] mask);
        logic [0:3][3:0] ret = '0;
        for (int i = 0; i < N; i++)
            ret[IdMap[(i + OFF) % N][0]] = 4'(IdMap[i][1]) ^ mask;
        return ret;
    endfunction

    function automatic int find_max_channel(input int channel[5]);
        int max = channel[0];
        for (int i = 1; i < 5; i++)
            if (channel[i] > max) max = channel[i];
        return max;
    endfunction

    localparam logic [0:3][3:0] Ids = map_slv_ids(4'h0);
    localparam int Max = find_max_channel('{-5, 8, 3, 21, 1});
endpackage

module const_function_array_writes (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_array_writes_pkg::*;
    if (Ids != 16'h9027) $fatal(1, "expected 16'h9027 for Ids, got %h", Ids);
    if (Max != 21) $fatal(1, "expected 21 for Max, got %h", Max);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= 32'(Ids) ^ Max;
    end
    always_ff @(posedge clk) runtime_o <= 32'(map_slv_ids(x[3:0]));
endmodule
