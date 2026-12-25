// Run: verilator --binary --timing -Wno-fatal --top-module repro constant-struct-equality.sv && ./obj_dir/Vrepro
module repro;
  typedef struct {logic [7:0] hi; logic [3:0] lo;} rec_t;
  localparam rec_t FIRST = '{8'h12, 4'h3};
  localparam rec_t SECOND = '{8'h12, 4'h4};
  localparam bit GOT = FIRST == SECOND;
  initial begin
    $display("got=%b expected=0", GOT);
    if (GOT !== 1'b0) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
