package cast_member_signal_pkg;
    typedef struct packed { int w; } cfg_t;
endpackage

module cast_member_signal_fail (
    input cast_member_signal_pkg::cfg_t signal
);
    localparam int BAD = signal.w'(1);
endmodule
