// Run: verilator --binary --timing -Wno-fatal --top-module repro nested-pattern-unmasked.sv && ./obj_dir/Vrepro
module repro;
  typedef enum logic [1:0] {A, B, C, D} e_t;
  typedef struct {logic [3:0] arr [0:1]; logic flag;} r4_t;
  typedef struct {logic [1:0] arr [0:1]; logic flag;} r2_t;
  typedef struct {e_t arr [0:1]; logic flag;} re_t;
  logic [7:0] a, b;
  r4_t x;
  r2_t y;
  re_t z;
  initial begin
    a = 8'h91;
    b = 8'ha7;
    #1;
    x = '{'{a[3:0], b[3:0]}, 1'b1};
    y = '{'{a[1:0], b[1:0]}, 1'b1};
    z = '{arr: '{e_t'(a[1:0]), e_t'(b[1:0])}, flag: 1'b1};
    $display("got=%h expected=17/7/7 (hex, 64 bits each)", {64'({x.arr[0], x.arr[1]}), 64'({y.arr[0], y.arr[1]}), 64'({z.arr[0], z.arr[1]})});
    if ({64'({x.arr[0], x.arr[1]}), 64'({y.arr[0], y.arr[1]}), 64'({z.arr[0], z.arr[1]})} !== {64'h17, 64'h7, 64'h7}) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
