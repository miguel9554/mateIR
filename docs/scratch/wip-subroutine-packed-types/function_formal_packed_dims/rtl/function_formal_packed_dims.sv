/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
module function_formal_packed_dims (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [63:0] q,
    output logic [63:0] q_plain,
    output logic [31:0] q_enum,
    output logic [103:0] q_struct,
    output logic [63:0] q_context,
    output logic [127:0] q_nested
);
    typedef struct packed { logic [3:0] a, b; } byte_t;
    typedef byte_t [3:0] words_t;
    typedef byte_t [1:0][1:0] pairs_t;
    typedef struct packed { logic [7:0] raw; } other_byte_t;
    typedef other_byte_t [3:0] other_words_t;
    typedef byte_t [1:0] narrow_words_t;
    typedef other_byte_t [1:0] narrow_other_t;
    typedef struct packed {logic [15:0] bits;} wide_word_t;
    typedef struct packed {narrow_other_t u;} nested_member_t;
    typedef union packed { logic [7:0] raw; byte_t fields; } view_t;
    typedef view_t [1:0] views_t;
    typedef enum logic [3:0] { A = 4'h1, B = 4'ha } code_t;
    typedef code_t [1:0] codes_t;
    typedef logic signed [1:0][3:0] matrix_t;
    typedef logic signed [3:0][7:0] signed_words_t;
    typedef enum logic [1:0] { I0, I1, I2 } ix_t;
    typedef enum logic [1:0] { J0, J1, J2 } other_ix_t;
    typedef enum logic signed [7:0] { NEG = -8'sd4, POS = 8'sd3 } signed_code_t;

    function automatic logic [15:0] pick(input words_t value, input logic [1:0] i);
        return {value[2], value[i].a, value[i].b};
    endfunction

    function automatic words_t update(input logic [31:0] value);
        update = value;
        update[2] = 8'hff;
    endfunction

    task automatic copy(input words_t value, output words_t result);
        words_t local_words;
        local_words = value;
        local_words[1].b = value[2].a;
        result = local_words;
        result[3].a = value[0].b;
    endtask

    function automatic logic [7:0] read_views(input views_t value, input logic i);
        return {value[i].fields.a, value[0].raw[2:0], value[1].raw[0]};
    endfunction

    function automatic code_t select_code(input codes_t value, input logic i);
        return value[i];
    endfunction

    function automatic logic [3:0] read_code(input code_t value);
        return value;
    endfunction

    function automatic logic [11:0] read_matrix(input matrix_t value, input logic i);
        return {value[1:0], value[i]};
    endfunction

    function automatic ix_t h(input logic k);
        return k ? I1 : I2;
    endfunction

    function automatic other_ix_t h2(input logic k);
        return k ? J0 : J1;
    endfunction

    function automatic signed_code_t signed_code(input logic k);
        return k ? NEG : POS;
    endfunction

    function automatic words_t mixed_return(input words_t l, input logic [31:0] v, input logic c);
        words_t local_words;
        local_words = l;
        return c ? local_words : v;
    endfunction

    function automatic words_t mixed_assign(input words_t l, input logic [31:0] v, input logic c);
        words_t local_words;
        local_words = l;
        mixed_assign = c ? local_words : v;
    endfunction

    function automatic other_words_t mixed_structs(input words_t l, input other_words_t k,
                                                    input logic c);
        words_t local_words = c ? l : k;
        return c ? local_words : k;
    endfunction

    function automatic logic signed [7:0] signed_arm(input logic signed [7:0] v);
        return v;
    endfunction

    function automatic narrow_other_t nested_return(
        input narrow_words_t l, input logic signed [7:0] v,
        input logic signed [11:0] z, input logic c, e
    );
        return c ? l : (e ? v : z);
    endfunction

    function automatic narrow_other_t nested_assign(
        input logic [15:0] l, input logic signed [7:0] v,
        input logic signed [11:0] z, input logic c, e
    );
        nested_assign = c ? l : (e ? signed_arm(v) : z);
    endfunction

    function automatic wide_word_t nested_single(
        input narrow_words_t l, input logic signed [7:0] v,
        input logic signed [11:0] z, input logic c, e
    );
        return c ? l : (e ? v : z);
    endfunction

    narrow_other_t nested_local, nested_variable, nested_continuous;
    nested_member_t nested_member;
    narrow_words_t nested_left;
    logic [15:0] nested_concat;
    logic signed [7:0] narrow_signed;
    logic signed [11:0] wide_signed;

    task automatic nested_writes(input narrow_words_t l, input logic signed [7:0] v,
                                 input logic signed [11:0] z, input logic c, e);
        narrow_other_t local_value = c ? l : (e ? v : z);
        nested_local = local_value;
        nested_variable = c ? l : (e ? v : z);
        nested_member.u = c ? l : (e ? v : z);
    endtask

    typedef struct packed { other_byte_t u; } destination_t;
    destination_t destination;
    other_words_t task_result;
    logic [31:0] mixed_out;

    task automatic write_module(input words_t l, input other_words_t k, input logic c);
        task_result = c ? l : k;
        destination.u = l;
    endtask

    logic [31:0] bits_in, copied;
    logic [11:0] wide_matrix;
    logic [1:0] difference, bits_or, bits_not, selected;
    logic indexed;
    logic [15:0] extended;
    logic [39:0] extended_cast;
    pairs_t pairs;
    other_words_t converted_return, converted_assign, converted_copy;
    assign bits_in = {d, ~d, d ^ 8'h5a, d ^ 8'ha5};
    assign pairs = bits_in;
    assign wide_matrix = read_matrix($signed(bits_in[11:0]), d[2]);
    always_comb copy(pairs, copied);
    always_comb copy(pairs, converted_copy);
    always_comb write_module(pairs, converted_assign, d[2]);
    assign mixed_out = mixed_structs(pairs, converted_assign, d[3]);

    assign difference = 2'd3 - h(d[0]);
    assign bits_or = h(d[1]) | 2'd1;
    assign bits_not = ~h(d[2]);
    assign indexed = d[h(d[3])];
    assign selected = d[4] ? h(d[5]) : h2(d[6]);
    assign extended = signed_code(d[7]);
    assign converted_return = mixed_return(pairs, ~bits_in, d[0]);
    assign converted_assign = mixed_assign(pairs, ~bits_in, d[1]);
    assign extended_cast = signed_words_t'(mixed_return(pairs, ~bits_in, d[0]));
    assign nested_left = {d, ~d};
    assign narrow_signed = d;
    assign wide_signed = {d, d[3:0]};
    assign nested_continuous = d[0] ? nested_left : (d[1] ? narrow_signed : wide_signed);
    assign nested_concat = {d[0] ? nested_left : (d[1] ? narrow_signed : wide_signed)};
    always_comb nested_writes(nested_left, narrow_signed, wide_signed, d[0], d[1]);

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= {pick(pairs, d[1:0]), copied, read_views(bits_in[15:0], d[0]),
                   read_code(select_code({A, B}, d[0])), 4'b0};
    always_ff @(posedge clk)
        q_plain <= {update(bits_in), read_matrix($signed(d[3:0]), d[0]),
                    read_matrix(d[3:0], d[1]), wide_matrix[7:0]};
    always_ff @(posedge clk) begin
        q_enum <= {7'b0, difference, bits_or, bits_not, indexed, selected, extended};
        q_struct <= {extended_cast[39:32], converted_return, converted_assign, converted_copy};
        q_context <= {task_result, mixed_out[31:8], destination.u};
        q_nested <= {nested_return(nested_left, narrow_signed, wide_signed, d[0], d[1]),
                     nested_assign(nested_left, narrow_signed, wide_signed, d[0], d[1]),
                     nested_single(nested_left, narrow_signed, wide_signed, d[0], d[1]),
                     nested_local, nested_variable, nested_member.u, nested_continuous, nested_concat};
    end
endmodule
