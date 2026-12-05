// A local localparam hides the wildcard-imported name of the same name from its declaration
// on: the later typedef is W = 4 bits wide (local), not p::W = 2.
package wildcard_local_localparam_sizes_typedef_pass_p;
    localparam int W = 2;
endpackage

module wildcard_local_localparam_sizes_typedef_pass (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] a,
    output wire [7:0] y
);
    import wildcard_local_localparam_sizes_typedef_pass_p::*;
    localparam W = 4;
    typedef struct packed { logic [W-1:0] f; } t;
    t v;
    assign v = a;
    assign y = {4'b0, v};
endmodule
