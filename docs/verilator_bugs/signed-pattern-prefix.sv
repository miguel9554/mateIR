// Run: verilator --binary --timing -Wno-fatal --top-module repro signed-pattern-prefix.sv && ./obj_dir/Vrepro
module repro;
  typedef logic signed [1:0][7:0] pair_t;
  localparam logic [23:0] CONSTANT = pair_t'{8'h92, 8'h34};
  logic [7:0] a, b;
  logic [23:0] live, control;
  pair_t v;
  initial begin
    a = 8'h92;
    b = 8'h34;
    #1;
    live = pair_t'{a, b};
    v = pair_t'{a, b};
    control = v;  // the same value through a variable is sign extended
    $display("control=%h", control);
    $display("got=%h expected=ff9234ff9234", {CONSTANT, live});
    if ({CONSTANT, live} !== 48'hff9234ff9234) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
