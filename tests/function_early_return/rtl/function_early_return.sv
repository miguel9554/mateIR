module function_early_return (
    input  logic clk,
    input  logic rst_n,
    input  logic [3:0] x,
    output logic [7:0] if_o, case_o, loop_o, nested_o, named_o,
    output logic [7:0] result_o, argument_o, task_o, caller_o, constant_o,
    output logic [7:0] side_effect_o
);
    function automatic logic [7:0] in_if(input logic [3:0] x);
        if (x[0]) return 8'h11;
        else if (x[1]) return 8'h22;
        return 8'h33;
    endfunction

    function automatic logic [7:0] in_case(input logic [3:0] x);
        case (x[1:0])
            0: return 8'h41;
            1: in_case = 8'h42;
            default: return 8'h43;
        endcase
        return in_case + 8'h10;
    endfunction

    function automatic logic [7:0] in_loop(input logic [3:0] x);
        logic [7:0] index;
        index = 8'h60;
        for (int i = 0; i < 4; i++) begin
            if (x[i]) return index;
            index = index + 8'd1;
        end
        return 8'hff;
    endfunction

    function automatic logic [7:0] nested(input logic [3:0] x);
        nested = 8'h70;
        if (x[0]) begin
            if (x[1]) begin
                logic [7:0] nested;
                nested = 8'h71;
                return nested;
            end
            nested = 8'h72;
        end
        if (x[2]) nested = nested + 8'd4;
    endfunction

    function automatic logic [7:0] named_result(input logic [3:0] x);
        named_result = 8'h55;
        if (x[0]) return 8'h11;
        if (x[1]) named_result = 8'h22;
    endfunction

    function automatic logic [7:0] with_output(input logic [3:0] x, output logic [7:0] arg);
        if (x[0]) begin
            arg = 8'h81;
            return 8'h82;
        end
        arg = 8'h83;
        return 8'h84;
    endfunction

    task automatic early_task(input logic [3:0] x, output logic [7:0] arg);
        arg = 8'h91;
        if (x[0]) return;
        arg = 8'h92;
    endtask

    function automatic logic [7:0] caller(input logic [3:0] x);
        logic [7:0] inner;
        if (x[3]) return 8'ha0;
        inner = in_if(x);
        return inner + 8'ha1;
    endfunction

    function automatic logic [7:0] constant_if(input logic [3:0] x);
        if (1'b1) return {4'hb, x};
        return 8'h44;
    endfunction

    logic [7:0] side_effect;
    function automatic void write_side_effect(input logic [3:0] x);
        side_effect = 8'hc0;
        if (x[0]) return;
        side_effect = 8'hc1;
    endfunction

    logic [7:0] result_d, argument_d, task_d;
    always_comb begin
        result_d = with_output(x, argument_d);
        early_task(x, task_d);
        write_side_effect(x);
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            if_o <= '0;
            case_o <= '0;
            loop_o <= '0;
            nested_o <= '0;
            named_o <= '0;
        end else begin
            if_o <= in_if(x);
            case_o <= in_case(x);
            loop_o <= in_loop(x);
            nested_o <= nested(x);
            named_o <= named_result(x);
        end
    end

    always_ff @(posedge clk) begin
        result_o <= result_d;
        argument_o <= argument_d;
        task_o <= task_d;
        caller_o <= caller(x);
        constant_o <= constant_if(x);
        side_effect_o <= side_effect;
    end
endmodule
