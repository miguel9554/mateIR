package a;
    localparam int W = 4;
    localparam logic [7:0] Mask = 8'hA5;
    typedef struct packed {logic [7:0] x;} T;
    function automatic logic [7:0] g(input logic [7:0] v);
        return v ^ Mask;
    endfunction
endpackage

package p;
    import a::*;
    function automatic logic [7:0] f(input logic [7:0] v);
        return g(v);
    endfunction
    task automatic g(input logic [7:0] v);
    endtask
endpackage

module package_import_package_task_shadow_fail (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= p::f(d);
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
