// Two independent extraction errors in two modules: both must be reported in one run.
module multi_err_init (input logic clk, input logic d, output logic q);
    initial q = 1'b0;
    always_ff @(posedge clk) q <= d;
endmodule

module multi_err_latch (input logic en, input logic d, output logic q);
    always_latch if (en) q = d;
endmodule

module multi_extraction_errors_fail (input logic clk, input logic en, input logic d,
                                     output logic q0, output logic q1);
    multi_err_init  u0 (.clk, .d, .q(q0));
    multi_err_latch u1 (.en, .d, .q(q1));
endmodule

// File-scope class after the module errors: its error must not hide the earlier ones.
class late_cls;
    string s;
endclass
