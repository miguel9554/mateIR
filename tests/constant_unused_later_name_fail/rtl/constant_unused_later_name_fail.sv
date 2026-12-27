module constant_unused_later_name_fail;
    localparam int SHADOW = 2;
    if (1) begin : g
        localparam int K = 0 && SHADOW;
        localparam int SHADOW = 3;
    end
endmodule
