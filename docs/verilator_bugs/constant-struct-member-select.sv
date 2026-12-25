// Run: verilator --binary --timing -Wno-fatal --top-module repro constant-struct-member-select.sv && ./obj_dir/Vrepro
module repro;
  typedef struct {logic [3:0] b; logic [3:0] m [0:1];} s_t;
  localparam s_t C = '{4'h1, '{4'h2, 4'h3}};
  localparam logic [3:0] GOT = C.m[1];
  initial begin
    $display("got=%h expected=3", GOT);
    if (GOT !== 4'h3) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
