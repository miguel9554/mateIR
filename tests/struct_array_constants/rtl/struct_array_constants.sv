module struct_array_constants (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [15:0] q, raw
);
    typedef struct {
        logic [3:0] down [4:3];
        logic [3:0] up [2:3];
    } payload_t;
    typedef logic [15:0] stream_t;

    function automatic payload_t update(input payload_t v, input logic [3:0] a);
        payload_t result;
        result = v;
        result.down[3][2:1] = a[1:0];
        result.up[2] = a;
        return result;
    endfunction

`ifdef VERILATOR
    // Use literal reference values for the array defaults and bit-stream cast.
    localparam payload_t ZEROED = '{down: '{4'h6, 4'h9}, up: '{4'h0, 4'h0}};
    localparam payload_t UPDATED = '{down: '{4'h6, 4'hF}, up: '{4'hB, 4'h0}};
    localparam payload_t P = '{down: '{4'hA, 4'h1}, up: '{4'h2, 4'hC}};
    localparam stream_t BITS = 16'hA12C;
    localparam logic [3:0] P_D4 = 4'hA, P_D3 = 4'h1, P_U2 = 4'h2, P_U3 = 4'hC;
    localparam logic [3:0] U_D4 = 4'h6, U_D3 = 4'hF, U_U2 = 4'hB, U_U3 = 4'h0;
`else
    localparam payload_t ZEROED = '{down: '{4'h6, 4'h9}, default: '0};
    localparam payload_t UPDATED = update(ZEROED, 4'hB);
    localparam payload_t P = payload_t'(16'hA12C);
    localparam stream_t BITS = stream_t'(P);
    localparam logic [3:0] P_D4 = P.down[4], P_D3 = P.down[3], P_U2 = P.up[2], P_U3 = P.up[3];
    localparam logic [3:0] U_D4 = UPDATED.down[4], U_D3 = UPDATED.down[3];
    localparam logic [3:0] U_U2 = UPDATED.up[2], U_U3 = UPDATED.up[3];
`endif
    if (BITS != 16'hA12C || P_D4 != 4'hA || P_D3 != 4'h1 ||
        P_U2 != 4'h2 || P_U3 != 4'hC ||
        U_D4 != 4'h6 || U_D3 != 4'hF || U_U2 != 4'hB || U_U3 != 4'h0) begin
        $fatal(1, "array member constant order or write");
    end

    logic [3:0] copy [4:3];
    assign copy = P.down;
    payload_t hw;
    assign hw = update(UPDATED, d[3:0]);
    logic [15:0] result;
    assign result = {copy[4] ^ d[7:4], copy[3], hw.down[3], hw.up[2]};
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= result;
    end
    always_ff @(posedge clk) raw <= result;
endmodule
