module uut_tb (
    uut_if.master _if
);
    typedef enum logic [1:0] {
        ST_IDLE,
        ST_SETUP,
        ST_ACCESS
    } state_e;

    state_e state;

    tb_pkg::lfsr#(64) rng = new(64'hC0FF_EE12_3456_789A);

    initial begin
        _if.PCLK = 1'b0;
        forever #5ns _if.PCLK = ~_if.PCLK;
    end

    initial begin
        _if.PRESETn = 1'b1;
        #1ns _if.PRESETn = 1'b0;
        #12ns _if.PRESETn = 1'b1;
    end

    initial begin
        repeat (400) @(posedge _if.PCLK);
        $finish;
    end

    always @(posedge _if.PCLK) begin
        logic [63:0] draw;

        if (!_if.PRESETn) begin
            state       <= ST_IDLE;
            _if.PSEL    <= 1'b0;
            _if.PENABLE <= 1'b0;
            _if.PWRITE  <= 1'b0;
            _if.PADDR   <= '0;
            _if.PWDATA  <= '0;
        end else begin
            draw = rng.get_next();
            case (state)
                ST_IDLE: begin
                    if (draw[0]) begin
                        state       <= ST_SETUP;
                        _if.PSEL    <= 1'b1;
                        _if.PENABLE <= 1'b0;
                        _if.PWRITE  <= draw[1];
                        _if.PADDR   <= draw[15:2];
                        _if.PWDATA  <= draw[47:16];
                    end else begin
                        state       <= ST_IDLE;
                        _if.PSEL    <= 1'b0;
                        _if.PENABLE <= 1'b0;
                    end
                end
                ST_SETUP: begin
                    state       <= ST_ACCESS;
                    _if.PENABLE <= 1'b1;
                end
                ST_ACCESS: begin
                    state       <= ST_IDLE;
                    _if.PSEL    <= 1'b0;
                    _if.PENABLE <= 1'b0;
                end
                default: begin
                    state <= ST_IDLE;
                end
            endcase
        end
    end
endmodule
