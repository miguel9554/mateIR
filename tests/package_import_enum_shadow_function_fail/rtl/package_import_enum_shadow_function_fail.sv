package a;
    localparam int W = 4;
    localparam logic [7:0] Mask = 8'hA5;
    typedef enum logic {S0, S1} k_t;
    typedef logic [3:0] T;
endpackage

module package_import_enum_shadow_function_fail (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    import a::*;
    function automatic logic [7:0] f(input logic [7:0] v);
        return v ^ 8'(S1);
    endfunction
    typedef enum {S0=5, S1=6} k_t;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= f(d);
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
