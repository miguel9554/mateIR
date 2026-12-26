// Run: verilator --binary --timing -Wno-fatal --top-module repro reversed-bounds-mapping.sv && ./obj_dir/Vrepro
module sub #(parameter logic [7:0] P [0:1] = '{0, 0}) (output logic [15:0] o);
  assign o = {P[0], P[1]};
endmodule

module copy (input logic [7:0] a, b, output logic [15:0] o);
  logic [7:0] from [0:1];
  logic [7:0] to [1:0];
  assign from = '{a, b};
  assign to = from;
  assign o = {to[1], to[0]};
endmodule

module repro;
  typedef logic [7:0] down_t [1:0];
  localparam down_t SOURCE = '{8'h91, 8'ha7};  // SOURCE[1]=91, SOURCE[0]=a7
  logic [7:0] copied [0:1];
  logic [15:0] param_value;
  logic [7:0] first, second;
  logic [15:0] plain_copy;
  copy c(first, second, plain_copy);
  sub #(.P(SOURCE)) u(param_value);
  initial begin
    first = 8'h91;
    second = 8'ha7;
    copied = down_t'{8'h91, 8'ha7};
    #1;
    $display("got=%h %h expected=91a791a7 91a7 (typed pattern, parameter override; plain copy)",
             {copied[0], copied[1], param_value}, plain_copy);
    if ({copied[0], copied[1], param_value, plain_copy} !==
        48'h91a791a791a7) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
