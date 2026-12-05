// An interface member type uses the interface's own parameter (overridden at the
// instantiation), not a same-named parameter of the instantiating module.
interface iface_member_own_param_override_pass_if #(parameter W = 2);
    logic [W-1:0] d;
endinterface

module iface_member_own_param_override_pass (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [5:0] a,
    output wire [7:0] y
);
    localparam W = 3;
    iface_member_own_param_override_pass_if #(.W(6)) b ();
    assign b.d = a;
    assign y = {2'b0, b.d};
endmodule
