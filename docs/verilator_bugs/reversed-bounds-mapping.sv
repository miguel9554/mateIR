// Run: verilator --binary --timing -Wno-fatal --top-module repro reversed-bounds-mapping.sv && ./obj_dir/Vrepro
module sub #(parameter logic [7:0] P [0:1] = '{0, 0}) (output logic [15:0] o);
  assign o = {P[0], P[1]};
endmodule

module repro;
  typedef logic [7:0] down_t [1:0];
  localparam down_t SOURCE = '{8'h91, 8'ha7};  // SOURCE[1]=91, SOURCE[0]=a7
  logic [7:0] copied [0:1];
  logic [15:0] param_value;
  sub #(.P(SOURCE)) u(param_value);
  initial begin
    copied = down_t'{8'h91, 8'ha7};
    #1;
    $display("got=%h expected=91a791a7 (typed pattern, parameter override)", {copied[0], copied[1], param_value});
    if ({copied[0], copied[1], param_value} !== 32'h91a791a7) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
