// An interface does not see its instantiating module's imports: M is neither an interface
// parameter nor visible in the interface's own scope.
package iface_member_no_module_scope_fail_p;
    localparam int M = 6;
endpackage

interface iface_member_no_module_scope_fail_if;
    logic [M-1:0] d;
endinterface

module iface_member_no_module_scope_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [5:0] a,
    output wire [7:0] y
);
    import iface_member_no_module_scope_fail_p::*;
    iface_member_no_module_scope_fail_if b ();
    assign b.d = a;
    assign y = {2'b0, b.d};
endmodule
