// Run: verilator --binary --timing -Wno-fatal --top-module repro unpacked-struct-parameter-override.sv && ./obj_dir/Vrepro
package pkg;
  typedef struct {logic [7:0] x; logic [3:0] y;} pt_t;
endpackage

module sub #(parameter pkg::pt_t P = '{8'h00, 4'h0}) (output logic [11:0] o);
  assign o = {P.x, P.y};
endmodule

module repro;
  localparam pkg::pt_t V = '{8'hab, 4'hc};
  logic [11:0] o;
  sub #(.P(V)) u(o);
  initial begin
    #1;
    $display("got=%h expected=abc", o);
    if (o !== 12'habc) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
