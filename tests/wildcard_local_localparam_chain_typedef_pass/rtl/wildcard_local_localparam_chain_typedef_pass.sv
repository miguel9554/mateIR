// Local localparams hide the wildcard-imported W from their declaration on, and a typedef
// declared AFTER them may use them: v is K = W + 1 = 5 bits wide (local W = 4, not p::W = 2).
package wildcard_local_localparam_chain_typedef_pass_p;
    localparam int W = 2;
endpackage

module wildcard_local_localparam_chain_typedef_pass (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [4:0] a,
    output wire [7:0] y
);
    import wildcard_local_localparam_chain_typedef_pass_p::*;
    localparam W = 4;
    localparam K = W + 1;
    typedef struct packed { logic [K-1:0] f; } t;
    t v;
    assign v = a;
    assign y = {3'b0, v};
endmodule
