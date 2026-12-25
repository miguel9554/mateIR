// Run: verilator --binary --timing -Wno-fatal --top-module repro enum-packed-pattern-item.sv && ./obj_dir/Vrepro
module repro;
  typedef enum logic [1:0] {A, B, C, D} digit_t;
  typedef digit_t [1:0] item_t;  // a 4-bit packed array
  typedef item_t row_t [0:1];
  item_t x;
  row_t row;
  logic [3:0] a, b;
  assign x = a;  // accepted
  initial begin
    a = 4'h1;
    b = 4'h7;
    #1;
    row = '{a, b};  // rejected
    #1;
    $display("got=%h expected=17", {row[0], row[1]});
    if ({row[0], row[1]} !== 8'h17) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
